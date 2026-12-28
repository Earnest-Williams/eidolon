/* Host checks for settings: declarations, inheritance, overrides,
   defaults, parsing and the store form. */
#include "../src/settings.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    settings s;
    settings_init(&s);
    unsigned from;
    const int layout=setting_find("keyboard.layout"), autosave=setting_find("log.autosave");
    const int bytes=setting_find("log.save_bytes");
    assert(layout==SET_KEYBOARD_LAYOUT && autosave==SET_LOG_AUTOSAVE && setting_find("nope")<0);
    assert(setting_find("keyboard.layou")<0 && setting_find("keyboard.layoutx")<0);
    /* Defaults are the safe values; a relaxation is off. */
    assert(setting_get(&s,SET_LOG_AUTOSAVE,SETTINGS_DOCUMENT,&from)==0 && from==SETTINGS_LEVELS);
    assert(setting_get(&s,SET_LOG_CONSOLE,SETTINGS_SYSTEM,0)==1);
    assert(setting_get(&s,SET_LAUNCH_DRAFT_BYTES,SETTINGS_SYSTEM,0)==1048576);
    assert(!setting_set(&s,SETTINGS_SYSTEM,SET_LAUNCH_DRAFT_BYTES,4095));
    assert(setting_set(&s,SETTINGS_SYSTEM,SET_LAUNCH_DRAFT_BYTES,4096));
    assert(setting_set(&s,SETTINGS_SYSTEM,SET_LAUNCH_DRAFT_BYTES,4194304));
    assert(!setting_set(&s,SETTINGS_SYSTEM,SET_LAUNCH_DRAFT_BYTES,4194305));
    setting_unset(&s,SETTINGS_SYSTEM,SET_LAUNCH_DRAFT_BYTES);
    /* Inheritance: nearest explicit value walking up from the level. */
    assert(setting_set(&s,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT,1));
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_DOCUMENT,&from)==1 && from==SETTINGS_SYSTEM);
    assert(setting_set(&s,SETTINGS_SANDBOX,SET_KEYBOARD_LAYOUT,0));
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_DOCUMENT,&from)==0 && from==SETTINGS_SANDBOX);
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,&from)==1 && from==SETTINGS_SYSTEM);
    assert(setting_set(&s,SETTINGS_DOCUMENT,SET_KEYBOARD_LAYOUT,1));
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_DOCUMENT,&from)==1 && from==SETTINGS_DOCUMENT);
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_SANDBOX,&from)==0 && from==SETTINGS_SANDBOX);
    setting_unset(&s,SETTINGS_SANDBOX,SET_KEYBOARD_LAYOUT);
    assert(setting_get(&s,SET_KEYBOARD_LAYOUT,SETTINGS_SANDBOX,&from)==1 && from==SETTINGS_SYSTEM);
    /* Ranges and parsing. */
    uint32_t v;
    assert(setting_parse(SET_KEYBOARD_LAYOUT,"uk",&v) && v==1 && !setting_parse(SET_KEYBOARD_LAYOUT,"de",&v));
    assert(setting_parse(SET_LOG_AUTOSAVE,"on",&v) && v==1 && setting_parse(SET_LOG_AUTOSAVE,"false",&v) && !v);
    assert(!setting_parse(SET_LOG_AUTOSAVE,"",&v) && !setting_parse(SET_LOG_AUTOSAVE,"yes",&v));
    assert(setting_parse((unsigned)bytes,"8192",&v) && v==8192);
    assert(!setting_parse((unsigned)bytes,"100",&v) && !setting_parse((unsigned)bytes,"65537",&v));
    assert(!setting_parse((unsigned)bytes,"99999999999",&v) && !setting_parse((unsigned)bytes,"12a",&v));
    assert(!setting_set(&s,SETTINGS_SYSTEM,(unsigned)bytes,100) && !setting_set(&s,9,0,0));
    assert(!setting_parse(SETTINGS_KEYS,"1",&v));
    char text[SETTINGS_VALUE];
    setting_format(SET_LOG_CONSOLE,3,text); assert(!strcmp(text,"error"));
    setting_format((unsigned)bytes,65536,text); assert(!strcmp(text,"65536"));
    setting_format(SET_LOG_AUTOSAVE,1,text); assert(!strcmp(text,"on"));
    /* Store form round trip, per level. */
    settings_init(&s);
    setting_set(&s,SETTINGS_SYSTEM,SET_LOG_AUTOSAVE,1);
    setting_set(&s,SETTINGS_SYSTEM,(unsigned)bytes,8192);
    setting_set(&s,SETTINGS_SANDBOX,SET_LOG_CONSOLE,0);
    char store[SETTINGS_TEXT];
    size_t n=settings_save(&s,SETTINGS_SYSTEM,store,sizeof(store));
    assert(n==strlen("log.autosave=on\nlog.save_bytes=8192\n") &&
           !memcmp(store,"log.autosave=on\nlog.save_bytes=8192\n",n));
    assert(!settings_save(&s,SETTINGS_SYSTEM,store,10)); /* does not fit */
    settings t;
    settings_init(&t);
    setting_set(&t,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT,1); /* replaced by the load */
    unsigned ignored;
    assert(settings_load(&t,SETTINGS_SYSTEM,store,n,&ignored)==2 && !ignored);
    assert(setting_get(&t,SET_LOG_AUTOSAVE,SETTINGS_SYSTEM,0)==1 &&
           setting_get(&t,(unsigned)bytes,SETTINGS_SYSTEM,0)==8192 &&
           setting_get(&t,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,&from)==0 && from==SETTINGS_LEVELS);
    /* Unknown keys and bad values are skipped and counted; malformed text
       leaves the store untouched. */
    const char *mixed="future.key=1\nlog.autosave=maybe\nkeyboard.layout=uk\n";
    assert(settings_load(&t,SETTINGS_SYSTEM,mixed,strlen(mixed),&ignored)==1 && ignored==2);
    assert(setting_get(&t,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,0)==1);
    assert(setting_get(&t,SET_LOG_AUTOSAVE,SETTINGS_SYSTEM,&from)==0 && from==SETTINGS_LEVELS);
    assert(settings_load(&t,SETTINGS_SYSTEM,"no-equals\n",10,&ignored)==-1);
    assert(settings_load(&t,SETTINGS_SYSTEM,"log.autosave=on",15,&ignored)==-1);
    assert(settings_load(&t,SETTINGS_SYSTEM,"a=\x01\n",4,&ignored)==-1);
    assert(setting_get(&t,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,0)==1);
    assert(settings_load(&t,SETTINGS_SYSTEM,"",0,&ignored)==0);
    assert(setting_get(&t,SET_KEYBOARD_LAYOUT,SETTINGS_SYSTEM,&from)==0 && from==SETTINGS_LEVELS);
    /* A rewrite keeps every line this build did not load: unknown keys and
       values only a newer build can parse. */
    char unknown[128];
    const size_t all=settings_unloaded(mixed,strlen(mixed),unknown,sizeof(unknown),0,0,
                                       SETTINGS_SYSTEM,SETTINGS_KEYS);
    assert(all==32 && !memcmp(unknown,"future.key=1\nlog.autosave=maybe\n",32));
    /* "Does not fit" is distinct from "none", so a rewrite can refuse. */
    assert(settings_unloaded(mixed,strlen(mixed),unknown,5,0,0,SETTINGS_SYSTEM,SETTINGS_KEYS)==
           SETTINGS_UNKNOWN_OVERFLOW);
    assert(settings_unloaded("keyboard.layout=uk\n",19,unknown,sizeof(unknown),0,0,
                             SETTINGS_SYSTEM,SETTINGS_KEYS)==0);
    /* A newer layout value survives an unrelated rewrite... */
    const char *newer="keyboard.layout=de\nlog.console=warn\n";
    settings sys_next;
    settings_init(&sys_next);
    assert(settings_load(&sys_next,SETTINGS_SYSTEM,newer,strlen(newer),&ignored)==1 && ignored==1);
    assert(setting_set(&sys_next,SETTINGS_SYSTEM,SET_LOG_CONSOLE,3));
    assert(settings_unloaded(newer,strlen(newer),unknown,sizeof(unknown),0,&sys_next,
                             SETTINGS_SYSTEM,SET_LOG_CONSOLE)==19 &&
           !memcmp(unknown,"keyboard.layout=de\n",19));
    /* ...but setting or unsetting that key, or writing it explicitly,
       supersedes it. */
    assert(settings_unloaded(newer,strlen(newer),unknown,sizeof(unknown),0,&sys_next,
                             SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT)==0);
    assert(setting_set(&sys_next,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT,1));
    assert(settings_unloaded(newer,strlen(newer),unknown,sizeof(unknown),0,&sys_next,
                             SETTINGS_SYSTEM,SETTINGS_KEYS)==0);
    /* The live resolver accepts a named launch layer, not a document
       layer, and restricts both untrusted store keys and system locks. */
    settings sys, alpha, beta;
    settings_init(&sys); settings_init(&alpha); settings_init(&beta);
    const char *profile="keyboard.layout=uk\nstorage.interrupts=off\nkeyboard.layout_locked=on\n";
    assert(settings_load_sandbox(&alpha,profile,strlen(profile),&ignored)==1 && ignored==2);
    /* A profile rewrite keeps the keys a sandbox may not set in this build. */
    char unscoped[128];
    assert(settings_unloaded(profile,strlen(profile),unscoped,sizeof(unscoped),1,&alpha,
                             SETTINGS_SANDBOX,SET_KEYBOARD_LAYOUT)==49 &&
           !memcmp(unscoped,"storage.interrupts=off\nkeyboard.layout_locked=on\n",49));
    assert(setting_for_sandbox(&sys,&alpha,SET_KEYBOARD_LAYOUT,&from)==1 && from==SETTINGS_SANDBOX);
    assert(setting_for_sandbox(&sys,&beta,SET_KEYBOARD_LAYOUT,&from)==0 && from==SETTINGS_LEVELS);
    assert(setting_for_sandbox(&sys,&alpha,SET_STORAGE_INTERRUPTS,&from)==1 && from==SETTINGS_LEVELS);
    assert(!setting_sandbox_allowed(SET_STORAGE_INTERRUPTS) && !setting_sandbox_allowed(SET_KEYBOARD_LAYOUT_LOCKED));
    assert(!setting_sandbox_locked(&sys,SET_KEYBOARD_LAYOUT));
    assert(setting_set(&sys,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT_LOCKED,1));
    assert(setting_for_sandbox(&sys,&alpha,SET_KEYBOARD_LAYOUT,&from)==0 && from==SETTINGS_LEVELS);
    assert(setting_set(&sys,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT,1));
    assert(setting_for_sandbox(&sys,&beta,SET_KEYBOARD_LAYOUT,&from)==1 && from==SETTINGS_SYSTEM);
    setting_unset(&sys,SETTINGS_SYSTEM,SET_KEYBOARD_LAYOUT_LOCKED);
    assert(setting_for_sandbox(&sys,&alpha,SET_KEYBOARD_LAYOUT,&from)==1 && from==SETTINGS_SANDBOX);
    assert(settings_sandbox_name_valid("a") && settings_sandbox_name_valid("build-9"));
    assert(!settings_sandbox_name_valid("") && !settings_sandbox_name_valid("../system"));
    assert(!settings_sandbox_name_valid("Alpha") && !settings_sandbox_name_valid("a b"));
    assert(!settings_sandbox_name_valid("-alpha") && !settings_sandbox_name_valid("alpha-"));
    assert(settings_sandbox_name_valid("abcdefghijklmnopqrstuvwx"));
    assert(!settings_sandbox_name_valid("abcdefghijklmnopqrstuvwxy"));
    puts("Settings sandbox: separate profiles, scoped keys and system lock PASS");
    puts("Settings: typed keys, three-level inheritance and overrides, defaults, store round trip PASS");
    return 0;
}
