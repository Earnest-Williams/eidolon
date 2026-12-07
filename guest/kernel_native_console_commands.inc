static void keyboard_command(const char *arg) {
    if(*arg && !equals(arg,"uk") && !equals(arg,"us")) {
        serial_write("usage: keyboard layout uk|us\n");
        return;
    }
    if(*arg && !setting_change(SET_KEYBOARD_LAYOUT,arg)) return;
    KLOG_BEGIN(LOG_KEYBOARD,LOG_INFO);
    serial_write("keyboard layout="); serial_write(kbd_layout_name(console_layout()));
    serial_write(console_state()->keyboard==CK_READY?" ps2=ready":" ps2=unavailable");
    serial_write(console_usb_keyboard()?" usb=ready\n":"\n");
    KLOG_END();
}
static void identity_command(const char *path) {
    efs_oid id;
    const efs_rc rc=efs_identity(&fs,0,0,path,&id);
    serial_write("identity "); serial_write(path);
    if(rc) { serial_write(" refused rc="); serial_hex_width((unsigned)rc,2); }
    else { serial_write(" "); oid_write(&id); }
    serial_write("\n");
}
