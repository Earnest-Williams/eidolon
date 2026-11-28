.section .rodata
.globl nl_good,nl_good_end,nl_fail,nl_fail_end,nl_spin,nl_spin_end,nl_oom,nl_oom_end
nl_good: .incbin NL_GOOD
nl_good_end:
nl_fail: .incbin NL_FAIL
nl_fail_end:
nl_spin: .incbin NL_SPIN
nl_spin_end:
nl_oom: .incbin NL_OOM
nl_oom_end:
.section .note.GNU-stack,"",@progbits
