# ADR-10: Protection levels and the development policy

Status: Accepted

## Decision
Dev profile: RDP0; WRP on S0 and S1 only while testing protection. Production: RDP1, WRP on S0, S1
and S11, option bytes locked until reset before every jump, BOR level 3, hardware IWDG. RDP2 only on
the burn board at M12. The profile difference is a short reviewed list in `boot_cfg.h`. See
docs/dev-policy-rdp.md.
