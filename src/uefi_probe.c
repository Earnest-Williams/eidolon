#include "uefi_probe.h"
#include "hash.h"
#include "probe_acpi.h"
#include "probe_data.h"

static probe_output *out;
static probe_input *in;
static efi_boot_services *bs;
static efi_handle dev, program, console;
static unsigned checksum_ok, sha_binding;
static const efi_system_table *system_table;
static _Alignas(16) uint8_t memory_map[256*1024];
static probe_native_state native_state;
static const efi_guid gop_guid = EFI_GOP_GUID;
static const efi_guid loaded_guid = EFI_LOADED_IMAGE_GUID;
static const efi_guid fs_guid = EFI_SIMPLE_FS_GUID;
static const efi_guid block_guid = EFI_BLOCK_IO_GUID;
static const efi_guid path_guid = EFI_DEVICE_PATH_GUID;
static const uint16_t data_path[] = {'\\','E','I','D','O','L','O','N','.','B','I','N',0};
static uint8_t payload[PROBE_DATA_SIZE];
static unsigned hw_crc;
struct cpu_regs {unsigned a,b,c,d;};

static void say(const char *s) {
    uint16_t buf[80];
    unsigned n = 0;
    while (*s) {
        const unsigned char x = (unsigned char)*s++;
        if (x == '\n') buf[n++] = '\r';
        buf[n++] = x;
        if (n >= 77 || !*s) {
            buf[n] = 0;
            if (out) (void)out->output_string(out, buf);
            n = 0;
        }
    }
}
static void hx(uint64_t n, unsigned digits) {
    char b[17];
    for (unsigned i = 0; i < digits; ++i)
        b[i] = "0123456789abcdef"[(n >> (4u*(digits-i-1u))) & 15];
    b[digits] = 0;
    say(b);
}
static struct cpu_regs id(unsigned a, unsigned c) {
    struct cpu_regs r;
    __asm__ volatile("cpuid" : "=a"(r.a),"=b"(r.b),"=c"(r.c),"=d"(r.d) : "a"(a),"c"(c));
    return r;
}
static int sha_ready(void) {
    if (id(0,0).a < 7 || !(id(7,0).b&(1u<<29)) || !(id(1,0).d&(1u<<26))) return 0;
    uintptr_t cr0,cr4;
    __asm__ volatile("mov %%cr0,%0; mov %%cr4,%1" : "=r"(cr0),"=r"(cr4));
    return !(cr0&12u) && (cr4&(1u<<9)); /* no EM/TS, OSFXSR enabled */
}
static uint32_t scalar_crc(const uint8_t *p, unsigned n) {
    uint32_t c = UINT32_MAX;
    while (n--) {
        c ^= *p++;
        for (unsigned j = 0; j < 8; ++j) c = (c>>1) ^ (UINT32_C(0x82f63b78) & (0u-(c&1)));
    }
    return ~c;
}
static uint32_t native_crc(const uint8_t *p, unsigned n) {
    uint64_t c = UINT32_MAX;
    for (; n >= 8; n -= 8, p += 8) {
        __asm__ volatile("crc32q (%1),%0" : "+r"(c) : "r"(p) : "memory");
    }
    while (n--) __asm__ volatile("crc32b %1,%0" : "+r"(c) : "q"(*p++));
    return ~(uint32_t)c;
}
static int eq(const char *a, const char *b) {
    for (; *a && *a==*b; ++a,++b) {}
    return *a==*b;
}
static int digest_matches(const uint8_t *a, const uint8_t *b) {
    for (unsigned i = 0; i < 32; ++i) if (a[i] != b[i]) return 0;
    return 1;
}
static const char *transport(void) {
    void *raw = 0;
    if (!dev || bs->handle_protocol(dev, &path_guid, &raw) != EFI_SUCCESS || !raw) return "unknown";
    const uint8_t *p = raw;
    const char *name = "other";
    for (unsigned remaining = 4096; remaining >= 4;) {
        unsigned len = p[2] | ((unsigned)p[3]<<8);
        if (len < 4 || len > remaining) return "malformed";
        if (p[0] == 0x7f) return name;
        if (p[0] == 3 && p[1] == 5) name = "usb";
        if (p[0] == 3 && p[1] == 18) name = "sata";
        if (p[0] == 3 && p[1] == 23) name = "nvme";
        if (p[0] == 3 && p[1] == 1) name = "ata";
        p += len;
        remaining -= len;
    }
    return "malformed";
}
static void probe(void) {
    struct cpu_regs d = id(0,0);
    struct cpu_regs f = d.a >= 1 ? id(1,0) : (struct cpu_regs){0,0,0,0};
    struct cpu_regs e = d.a >= 7 ? id(7,0) : (struct cpu_regs){0,0,0,0};
    unsigned chars[3] = { d.b,d.d,d.c };
    char cpu[13];
    for (unsigned i = 0; i < 12; ++i) cpu[i]=(char)(chars[i/4]>>(8*(i%4)));
    cpu[12]=0;
    say("EIDOLON_PROBE cpu="); say(cpu);
    say(" signature="); hx(f.a,8);
    say(" sse42="); hx((f.c>>20)&1,1);
    say(" avx2="); hx((e.b>>5)&1,1);
    say(" sha="); hx((e.b>>29)&1,1);
    say(" transport="); say(transport());
    void *proto = 0;
    if (dev && bs->handle_protocol(dev, &block_guid, &proto) == EFI_SUCCESS && proto) {
        efi_block_io *io = proto;
        if (io->media) {
            say(" block-bytes="); hx(io->media->block_size,8);
            say(" readonly="); hx(!!io->media->readonly,1);
        }
    }
    say("\n");
    efi_handle *handles=0;
    size_t count=0;
    if (bs->locate_handle_buffer(EFI_BY_PROTOCOL,&block_guid,0,&count,&handles) == EFI_SUCCESS) {
        say("EIDOLON_PROBE block-handles="); hx(count,8); say("\n");
        (void)bs->free_pool(handles);
    }
}
static const char *read_payload(void) {
    void *raw = 0;
    if (!dev || bs->handle_protocol(dev,&fs_guid,&raw) != EFI_SUCCESS || !raw) return "no-boot-filesystem";
    probe_fs *fs=raw;
    probe_file *root=0,*file=0;
    if (fs->open_volume(fs,&root) != EFI_SUCCESS || !root) return "open-volume";
    const efi_status status=root->open(root,&file,data_path,1,0); /* EFI_FILE_MODE_READ */
    (void)root->close(root);
    if (status != EFI_SUCCESS || !file) return "open-fixture";
    unsigned obtained=0;
    const char *fail=0;
    while (obtained < sizeof(payload)) {
        size_t want=sizeof(payload)-obtained;
        if (file->read(file,&want,payload+obtained) != EFI_SUCCESS || !want ||
            want > sizeof(payload)-obtained) { fail="read-size"; break; }
        obtained+=(unsigned)want;
    }
    if (!fail) {
        uint8_t extra;
        size_t n=1;
        if (file->read(file,&n,&extra) != EFI_SUCCESS || n) fail="read-eof";
    }
    (void)file->close(file);
    return fail;
}
static void check(void) {
    checksum_ok=0; sha_binding=0;
    const char *failure = read_payload();
    if (failure) { say("EIDOLON_CHECK_FAIL reason="); say(failure); say("\n"); return; }
    uint8_t hash[32];
    tw_hash(payload, sizeof(payload), hash);
    const uint32_t scalar = scalar_crc(payload,sizeof(payload));
    if (scalar != fixture_crc || !digest_matches(hash,fixture_sha)) {
        say("EIDOLON_CHECK_FAIL reason=fixture-mismatch\n"); return;
    }
    static const uint8_t vector[] = "123456789";
    const int verified = hw_crc && native_crc(vector,9) == UINT32_C(0xe3069283)
                               && native_crc(payload,sizeof(payload)) == scalar;
    const int sha_available=sha_ready();
    const enum sha_choice chosen=tw_hash_try(payload,sizeof(payload),hash,
                                               sha_available ? tw_hash_x86_sha : 0);
    checksum_ok=1; sha_binding=chosen==SHA_VERIFIED ? 2 : 1;
    say("EIDOLON_CHECK_OK bytes="); hx(sizeof(payload),8);
    say(" crc32c="); hx(scalar,8);
    say(" impl="); say(verified ? "sse42" : "scalar");
    say(" reason="); say(verified ? "oracle-pass" : hw_crc ? "oracle-rejected" : "not-advertised");
    say(" sha256="); for (unsigned i=0;i<sizeof(hash);++i) hx(hash[i],2);
    say(" sha-impl="); say(chosen==SHA_VERIFIED ? "sha-ni" : "scalar");
    say(" sha-reason="); say(chosen==SHA_VERIFIED ? "oracle-pass" :
                             chosen==SHA_REJECTED ? "oracle-rejected" : "capability-unavailable");
    say("\n");
}
static int framebuffer(void) {
    void *raw=0;
    if (!console || bs->handle_protocol(console,&gop_guid,&raw)!=EFI_SUCCESS || !raw) {
        efi_handle *handles=0;
        size_t count=0;
        const efi_status result=bs->locate_handle_buffer(EFI_BY_PROTOCOL,&gop_guid,0,&count,&handles);
        if (result!=EFI_SUCCESS || !handles) return 0;
        raw=0;
        /* With several non-console GPU handles, don't assume which is visible. */
        if (count==1) (void)bs->handle_protocol(handles[0],&gop_guid,&raw);
        (void)bs->free_pool(handles);
        if (!raw) return 0;
    }
    const probe_gop_mode *m=((probe_gop *)raw)->mode;
    if (!m || !m->info || m->info_size<sizeof(*m->info)) return 0;
    const probe_gop_info *i=m->info;
    /* Common byte-ordered 32-bit modes only. Grayscale is identical in both. */
    if (i->pixel_format>1 || i->width<280 || i->height<158 ||
        i->stride<i->width || i->stride>16384 || i->height>16384 ||
        !m->base || (m->base&3) || (uint64_t)i->stride*i->height*4u>m->bytes ||
        m->base>UINT64_MAX-m->bytes) return 0;
    native_state.pixels=(volatile uint32_t *)(uintptr_t)m->base;
    native_state.width=i->width;
    native_state.height=i->height;
    native_state.stride=i->stride;
    native_state.checksum_ok=checksum_ok;
    native_state.sha_binding=sha_binding;
    native_state.ps2_advertised=probe_8042_advertised(system_table);
    return 1;
}
static efi_status enter_native(void) {
    if (!framebuffer()) {
        say("EIDOLON_NATIVE_UNAVAILABLE reason=no-linear-gop\n"); return EFI_SUCCESS;
    }
    say(native_state.ps2_advertised ? "EIDOLON_NATIVE_ACPI_8042 present\n" : "EIDOLON_NATIVE_ACPI_8042 absent\n");
    say("EIDOLON_NATIVE_ENTER: exiting firmware; screen proof, reset to return\n");
    for (unsigned i=0; i<4; ++i) {
        size_t bytes=sizeof(memory_map), map_key, descriptor;
        uint32_t revision;
        const efi_status s=bs->get_memory_map(&bytes,(efi_memory_descriptor *)memory_map,
                                             &map_key,&descriptor,&revision);
        if (s!=EFI_SUCCESS || bytes<descriptor || descriptor<sizeof(efi_memory_descriptor) ||
            bytes>sizeof(memory_map) || bytes%descriptor || revision!=1) {
            if (!i) return EFI_BAD_BUFFER_SIZE;
            break;
        }
        const efi_status status=bs->exit_boot_services(program,map_key);
        if (status==EFI_SUCCESS) probe_enter_native(&native_state);
        /* The map key can become stale. After the first attempt, perform
         * only GetMemoryMap / ExitBootServices until success or fail closed. */
        if (status!=EFI_INVALID_PARAMETER) break;
    }
    for (;;) __asm__ volatile("cli; hlt");
}
efi_status efi_main(efi_handle self, efi_system_table *st) {
    system_table=st; program=self; console=st->console_out_handle;
    out=st->con_out; in=st->con_in; bs=st->boot_services;
    void *loader=0;
    if (!out || !bs) return EFI_INVALID_PARAMETER;
    if (bs->handle_protocol(self,&loaded_guid,&loader) == EFI_SUCCESS && loader)
        dev=((efi_loaded_image *)loader)->device_handle;
    hw_crc=id(0,0).a >= 1 && ((id(1,0).c >> 20) & 1u);
    say("\nEIDOLON_REMOVABLE v1 firmware-mode read-only\n");
    probe(); check();
    if (!in || !in->wait_event) { say("EIDOLON_SHELL no-input\n"); return EFI_SUCCESS; }
    say("EIDOLON_SHELL ready (help, probe, check, native, exit)\n");
    char line[32]; unsigned n=0, over=0;
    say("eidolon> ");
    for (;;) {
        size_t index;
        if (bs->wait_for_event(1,&in->wait_event,&index) != EFI_SUCCESS) return EFI_INVALID_PARAMETER;
        probe_key key={0,0};
        const efi_status status = in->read_key(in,&key);
        if (status==EFI_NOT_READY) continue;
        if (status!=EFI_SUCCESS) return status;
        if (key.chr=='\r' || key.chr=='\n') {
            say("\n"); line[n]=0;
            if (over) say("Command too long\n");
            else if (eq(line,"exit")) { say("EIDOLON_SHELL exit\n"); return EFI_SUCCESS; }
            else if (eq(line,"check")) check();
            else if (eq(line,"native")) {
                const efi_status rc=enter_native();
                if (rc!=EFI_SUCCESS) return rc;
            }
            else if (eq(line,"probe")) probe();
            else if (eq(line,"help")) say("probe: hardware facts; check: read and check the test file; native: post-firmware console if supported; exit: return to firmware\n");
            else if (n) say("Unknown command\n");
            n=0; over=0; say("eidolon> ");
        } else if (key.chr==8 && n && !over) {
            --n; say("\b \b");
        } else if (key.chr>=32 && key.chr<127 && !over) {
            if (n >= sizeof(line)-1) { over=1; continue; }
            line[n++]=(char)key.chr;
            const char echo[]={ (char)key.chr,0 };
            say(echo);
        }
    }
}
