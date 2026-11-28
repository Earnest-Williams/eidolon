/* Upstream VM was built with LUA_USE_LONGJMP. Use the native ABI implementation. */
#include "native_jump.S"
.globl _setjmp,_longjmp
.set _setjmp,en_setjmp
.set _longjmp,en_longjmp
