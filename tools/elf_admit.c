#include "runtime.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static int refuse(void) {
    fputs("refuse: invalid stored ELF\n", stderr);
    return 1;
}

static int read_error(const char *path) {
    fprintf(stderr, "elf-admit: cannot read a stable regular file: %s\n", path);
    return 2;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: elf-admit FILE\n", stderr);
        return 2;
    }
    const char *path = argv[1];
    const int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return read_error(path);

    struct stat attr;
    if (fstat(fd, &attr) || !S_ISREG(attr.st_mode) || attr.st_size < 0) {
        close(fd);
        return read_error(path);
    }
    if ((uintmax_t)attr.st_size > GU_RT_STATIC_ELF_FILE_MAX) {
        close(fd);
        return refuse();
    }

    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        return read_error(path);
    }
    const size_t size = (size_t)attr.st_size;
    uint8_t *bytes = malloc(size + 1);
    if (!bytes) {
        fclose(file);
        return read_error(path);
    }
    const size_t n = fread(bytes, 1, size + 1, file);
    const int complete = n == size && feof(file) && !ferror(file);
    const int closed = fclose(file);
    if (!complete || closed) {
        free(bytes);
        return read_error(path);
    }

    gu_static_elf_info info;
    const int admitted = gu_rt_inspect_static(bytes, size, &info);
    free(bytes);
    if (!admitted)
        return refuse();
    if (printf("admit entry=0x%" PRIx64 " phdr=0x%" PRIx64
               " load_segments=%u static_pages=%u mapped_pages=%u\n",
               info.entry, info.phdr, info.load_segments, info.static_pages,
               info.mapped_pages) < 0 ||
        fflush(stdout) == EOF)
        return 2;
    return 0;
}
