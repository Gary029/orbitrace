Blind campaign: 28/30 correct (93%), 0 false alarm(s) in clean periods, 0 platform stall(s) reported

| run | injected | verdict | culprit | correct | detect (ms) | verdict (ms) |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | slow-server | slow_server | bus_server | yes | 7 | 71 |
| 2 | ai-spike | cpu_hog | ai_preproc | yes | 89 | 149 |
| 3 | inversion | priority_inversion | hk_logger | yes | 59 | 119 |
| 4 | slow-server | slow_server | bus_server | yes | 14 | 78 |
| 5 | ai-spike | cpu_hog | ai_preproc | yes | 14 | 72 |
| 6 | inversion | priority_inversion | hk_logger | yes | 35 | 102 |
| 7 | inversion | priority_inversion | hk_logger | yes | 23 | 91 |
| 8 | nav-search | cpu_hog | nav_filter | yes | 46 | 105 |
| 9 | drift | self_drift | attitude_ctl | yes | 1008 | 1069 |
| 10 | nav-search | missed |  | NO | - | - |
| 11 | ai-spike | cpu_hog | ai_preproc | yes | 27 | 87 |
| 12 | inversion | priority_inversion | hk_logger | yes | 57 | 143 |
| 13 | inversion | priority_inversion | hk_logger | yes | 33 | 103 |
| 14 | slow-server | slow_server | bus_server | yes | 12 | 91 |
| 15 | nav-search | cpu_hog | nav_filter | yes | 220 | 278 |
| 16 | ai-spike | cpu_hog | ai_preproc | yes | 14 | 76 |
| 17 | slow-server | slow_server | bus_server | yes | 12 | 81 |
| 18 | slow-server | slow_server | bus_server | yes | 9 | 82 |
| 19 | slow-server | slow_server | bus_server | yes | 12 | 78 |
| 20 | slow-server | slow_server | bus_server | yes | 8 | 75 |
| 21 | drift | self_drift | attitude_ctl | yes | 1040 | 1100 |
| 22 | nav-search | cpu_hog | nav_filter | yes | 767 | 827 |
| 23 | nav-search | missed |  | NO | - | - |
| 24 | ai-spike | cpu_hog | ai_preproc | yes | 22 | 90 |
| 25 | ai-spike | cpu_hog | ai_preproc | yes | 17 | 84 |
| 26 | inversion | priority_inversion | hk_logger | yes | 62 | 173 |
| 27 | slow-server | slow_server | bus_server | yes | 6 | 81 |
| 28 | ai-spike | cpu_hog | ai_preproc | yes | 10 | 75 |
| 29 | nav-search | cpu_hog | nav_filter | yes | 65 | 127 |
| 30 | ai-spike | cpu_hog | ai_preproc | yes | 54 | 116 |

Confusion matrix (rows = injected, columns = verdict)

| injected | cpu_hog | missed | priority_inversion | self_drift | slow_server |
| --- | --- | --- | --- | --- | --- |
| ai-spike | 8 | 0 | 0 | 0 | 0 |
| inversion | 0 | 0 | 6 | 0 | 0 |
| slow-server | 0 | 0 | 0 | 0 | 8 |
| drift | 0 | 0 | 0 | 2 | 0 |
| nav-search | 4 | 2 | 0 | 0 | 0 |

Time from fault start to verdict, correct runs (ms)

| fault | runs | median | worst |
| --- | --- | --- | --- |
| slow-server | 8 | 80 | 91 |
| ai-spike | 8 | 85 | 149 |
| inversion | 6 | 111 | 173 |
| nav-search | 4 | 203 | 827 |
| drift | 2 | 1085 | 1100 |
