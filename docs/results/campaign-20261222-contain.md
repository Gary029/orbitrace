Blind campaign: 26/30 correct (87%), 1 false alarm(s) in clean periods, 0 platform stall(s) reported

| run | injected | verdict | culprit | correct | detect (ms) | verdict (ms) |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | ai-spike | cpu_hog | ai_preproc | yes | 19 | 89 |
| 2 | ai-spike | cpu_hog | ai_preproc | yes | 17 | 84 |
| 3 | nav-search | self_drift | nav_filter | yes | 557 | 631 |
| 4 | nav-search | self_drift | nav_filter | yes | 566 | 636 |
| 5 | inversion | priority_inversion | hk_logger | yes | 20 | 132 |
| 6 | nav-search | self_drift | nav_filter | yes | 569 | 643 |
| 7 | inversion | priority_inversion | hk_logger | yes | 36 | 166 |
| 8 | inversion | priority_inversion | hk_logger | yes | 22 | 176 |
| 9 | drift | self_drift | attitude_ctl | yes | 880 | 950 |
| 10 | slow-server | slow_server | bus_server | yes | 11 | 116 |
| 11 | nav-search | missed |  | NO | - | - |
| 12 | slow-server | slow_server | bus_server | yes | 14 | 117 |
| 13 | inversion | priority_inversion | hk_logger | yes | 66 | 169 |
| 14 | ai-spike | cpu_hog | ai_preproc | yes | 22 | 84 |
| 15 | slow-server | slow_server | bus_server | yes | 9 | 90 |
| 16 | nav-search | cpu_hog | nav_filter | yes | 102 | 165 |
| 17 | drift | self_drift | attitude_ctl | yes | 798 | 861 |
| 18 | nav-search | missed |  | NO | - | - |
| 19 | ai-spike | cpu_hog | ai_preproc | yes | 10 | 75 |
| 20 | inversion | self_drift | attitude_ctl | NO | -964 | 342 |
| 21 | nav-search | self_drift | nav_filter | yes | 1338 | 1407 |
| 22 | nav-search | missed |  | NO | - | - |
| 23 | drift | self_drift | attitude_ctl | yes | 890 | 958 |
| 24 | nav-search | self_drift | nav_filter | yes | 544 | 614 |
| 25 | slow-server | slow_server | bus_server | yes | 12 | 91 |
| 26 | drift | self_drift | attitude_ctl | yes | 967 | 1035 |
| 27 | ai-spike | cpu_hog | ai_preproc | yes | 33 | 103 |
| 28 | ai-spike | cpu_hog | ai_preproc | yes | 22 | 91 |
| 29 | ai-spike | cpu_hog | ai_preproc | yes | 60 | 123 |
| 30 | ai-spike | cpu_hog | ai_preproc | yes | 30 | 96 |

Confusion matrix (rows = injected, columns = verdict)

| injected | cpu_hog | missed | priority_inversion | self_drift | slow_server |
| --- | --- | --- | --- | --- | --- |
| ai-spike | 8 | 0 | 0 | 0 | 0 |
| inversion | 0 | 0 | 4 | 1 | 0 |
| slow-server | 0 | 0 | 0 | 0 | 4 |
| drift | 0 | 0 | 0 | 4 | 0 |
| nav-search | 1 | 3 | 0 | 5 | 0 |

False alarms (verdicts outside every fault window)

- incident 12: self_drift / attitude_ctl (7/7 samples, late 2.6 ms, own CPU time per job drifting up)

Time from fault start to verdict, correct runs (ms)

| fault | runs | median | worst |
| --- | --- | --- | --- |
| ai-spike | 8 | 90 | 123 |
| nav-search | 6 | 633 | 1407 |
| inversion | 4 | 168 | 176 |
| drift | 4 | 954 | 1035 |
| slow-server | 4 | 104 | 117 |
