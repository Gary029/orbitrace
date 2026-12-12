Containment on vs off, same blind fault sequence

A control cycle is lost when attitude_ctl's job missed its 10 ms deadline or never ran;
counted from each fault's start to 1 s after its end (400 cycles per fault).

| Fault | Runs | Cycles lost, advise only | Cycles lost, contained | Reduction | Worst response, advise / contained | Watchdog resets, advise / contained |
| --- | --- | --- | --- | --- | --- | --- |
| inversion | 5 | 398 | 24 | 94 % | 5 / 358 ms | 5 / 0 |
| slow-server | 4 | 317 | 16 | 95 % | 60 / 156 ms | 0 / 0 |
| ai-spike | 8 | 116 | 4 | 97 % | 29 / 18 ms | 0 / 0 |
| nav-search | 9 | 45 | 3 | 93 % | 39 / 34 ms | 0 / 0 |
| drift | 4 | 53 | 61 | -15 % | 17 / 26 ms | 0 / 0 |
| **all faults** | 30 | 929 | 108 | 88 % | 60 / 358 ms | 5 / 0 |
