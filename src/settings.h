#ifndef EIDOLON_SETTINGS_H
#define EIDOLON_SETTINGS_H
#include <stddef.h>
#include <stdint.h>

/* Settings that inherit (plan section 4, milestone 1).
 *
 * Keys are typed and declared here with a default, a range or a set of
 * names, and a description. Relaxations default to the safe value. There
 * are three levels: system, sandbox and document. The effective value at a
 * level is the nearest explicit value walking up from it, else the
 * default. The native sandbox uses the scoped resolver: only eligible
 * keys may override, and a system lock masks lower values.
 *
 * The system store is /system/settings. A named native launch profile
 * may have a separate sandbox store; document stores remain a model. */
enum { SETTINGS_SYSTEM, SETTINGS_SANDBOX, SETTINGS_DOCUMENT, SETTINGS_LEVELS };
enum { SETTING_BOOL, SETTING_ENUM, SETTING_UINT };
enum setting_key { SET_KEYBOARD_LAYOUT, SET_LOG_AUTOSAVE, SET_LOG_CONSOLE, SET_LOG_SAVE_BYTES,
                   SET_STORAGE_INTERRUPTS, SET_KEYBOARD_LAYOUT_LOCKED, SET_MODEL_WAIT_SECONDS,
                   SET_REPLAY_RECORD, SET_REPLAY_RECORD_LOCKED, SET_REPLAY_LOG_BYTES,
                   SET_LAUNCH_CALLS_PER_PERIOD, SET_LAUNCH_OUTPUT_PER_PERIOD, SET_LAUNCH_DRAFT_BYTES,
                   SETTINGS_KEYS };
enum { SETTINGS_TEXT=1024, SETTINGS_VALUE=24, SETTINGS_SANDBOX_NAME=24 };
typedef struct {
    const char *name, *description;
    unsigned type;
    uint32_t fallback, min, max;
    const char *const *names; /* SETTING_ENUM: max+1 names */
} setting_def;
typedef struct {
    uint8_t explicit_value[SETTINGS_LEVELS][SETTINGS_KEYS];
    uint32_t value[SETTINGS_LEVELS][SETTINGS_KEYS];
} settings;

const setting_def *setting_def_of(unsigned key);
/* Key index for a name, or -1. */
int setting_find(const char *name);
void settings_init(settings *);
void settings_copy(settings *,const settings *);
/* Effective value at a level; *from receives the level it came from, or
   SETTINGS_LEVELS for the default. */
uint32_t setting_get(const settings *,unsigned key,unsigned level,unsigned *from);
/* Only a controller-selected sandbox profile supplies the optional layer.
   An absent profile, prohibited key or active lock resolves at system level.
   This resolver does not grant any worker authority. */
int setting_sandbox_allowed(unsigned key);
int setting_sandbox_locked(const settings *system,unsigned key);
uint32_t setting_for_sandbox(const settings *system,const settings *profile,unsigned key,unsigned *from);
/* Safe, exact namespace for controller-chosen named profiles. */
int settings_sandbox_name_valid(const char *name);
int settings_load_sandbox(settings *,const char *text,size_t n,unsigned *ignored);
/* Parse a value for a key: 1 and *out, or 0 when it is not valid. */
int setting_parse(unsigned key,const char *text,uint32_t *out);
/* The value as text (a name, on/off, or decimal), NUL-terminated. */
void setting_format(unsigned key,uint32_t value,char out[SETTINGS_VALUE]);
int setting_set(settings *,unsigned level,unsigned key,uint32_t value);
void setting_unset(settings *,unsigned level,unsigned key);
/* Store form of one level: its explicit values, in key order. */
size_t settings_save(const settings *,unsigned level,char *out,size_t cap);
/* Replace one level from its store form. Lines with an unknown key or an
   invalid value are skipped and counted in *ignored; returns the number of
   values loaded, or -1 if the text is not lines of key=value. */
int settings_load(settings *,unsigned level,const char *text,size_t n,unsigned *ignored);
/* The lines of a store that this build does not load, so a rewrite keeps
   a newer build's settings: an unknown key, a value this build cannot
   parse, or (when 'scoped') a key a sandbox profile may not set here.
   Lines the rewrite supersedes are left out: those whose key is explicit
   at 'level' in 'written', and those for key 'changed', the key being set
   or unset (SETTINGS_KEYS for none). Pass written=0 to keep every unloaded
   line. Returns their length (0 when there are none), or
   SETTINGS_UNKNOWN_OVERFLOW when they do not fit in 'cap'; a caller must
   then refuse the rewrite rather than drop them. Only call it on text that
   loaded (settings_load did not return -1). */
#define SETTINGS_UNKNOWN_OVERFLOW SIZE_MAX
size_t settings_unloaded(const char *text,size_t n,char *out,size_t cap,int scoped,
                         const settings *written,unsigned level,unsigned changed);
#endif
