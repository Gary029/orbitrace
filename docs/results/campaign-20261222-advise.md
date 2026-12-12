Blind campaign: 29/30 correct (97%), 0 false alarm(s) in clean periods, 0 platform stall(s) reported

| run | injected | verdict | culprit | correct | detect (ms) | verdict (ms) |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | ai-spike | cpu_hog | ai_preproc | yes | 13 | 76 |
| 2 | ai-spike | cpu_hog | ai_preproc | yes | 169 | 236 |
| 3 | nav-search | self_drift | nav_filter | yes | 525 | 592 |
| 4 | nav-search | missed |  | NO | - | - |
| 5 | inversion | priority_inversion | hk_logger | yes | 43 | 113 |
| 6 | nav-search | cpu_hog | nav_filter | yes | 27 | 90 |
| 7 | inversion | priority_inversion | hk_logger | yes | 36 | 120 |
| 8 | inversion | priority_inversion | hk_logger | yes | 50 | 115 |
| 9 | drift | self_drift | attitude_ctl | yes | 850 | 913 |
| 10 | slow-server | slow_server | bus_server | yes | 18 | 96 |
| 11 | nav-search | self_drift | nav_filter | yes | 561 | 627 |
| 12 | slow-server | slow_server | bus_server | yes | 8 | 85 |
| 13 | inversion | priority_inversion | hk_logger | yes | 13 | 88 |
| 14 | ai-spike | cpu_hog | ai_preproc | yes | 16 | 81 |
| 15 | slow-server | slow_server | bus_server | yes | 7 | 80 |
| 16 | nav-search | self_drift | nav_filter | yes | 540 | 606 |
| 17 | drift | self_drift | attitude_ctl | yes | 917 | 983 |
| 18 | nav-search | self_drift | nav_filter | yes | 496 | 562 |
| 19 | ai-spike | cpu_hog | ai_preproc | yes | 60 | 123 |
| 20 | inversion | priority_inversion | hk_logger | yes | 13 | 106 |
| 21 | nav-search | self_drift | nav_filter | yes | 512 | 577 |
| 22 | nav-search | self_drift | nav_filter | yes | 580 | 643 |
| 23 | drift | self_drift | attitude_ctl | yes | 765 | 828 |
| 24 | nav-search | self_drift | nav_filter | yes | 560 | 624 |
| 25 | slow-server | slow_server | bus_server | yes | 11 | 94 |
| 26 | drift | self_drift | attitude_ctl | yes | 762 | 825 |
| 27 | ai-spike | cpu_hog | ai_preproc | yes | 58 | 123 |
| 28 | ai-spike | cpu_hog | ai_preproc | yes | -27 | 39 |
| 29 | ai-spike | cpu_hog | ai_preproc | yes | 16 | 82 |
| 30 | ai-spike | cpu_hog | ai_preproc | yes | 26 | 95 |

Confusion matrix (rows = injected, columns = verdict)

| injected | cpu_hog | missed | priority_inversion | self_drift | slow_server |
| --- | --- | --- | --- | --- | --- |
| ai-spike | 8 | 0 | 0 | 0 | 0 |
| inversion | 0 | 0 | 5 | 0 | 0 |
| slow-server | 0 | 0 | 0 | 0 | 4 |
| drift | 0 | 0 | 0 | 4 | 0 |
| nav-search | 1 | 1 | 0 | 7 | 0 |

Time from fault start to verdict, correct runs (ms)

| fault | runs | median | worst |
| --- | --- | --- | --- |
| ai-spike | 8 | 88 | 236 |
| nav-search | 8 | 599 | 643 |
| inversion | 5 | 113 | 120 |
| drift | 4 | 871 | 983 |
| slow-server | 4 | 89 | 96 |
