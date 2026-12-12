# Orbitrace demo video: script (target 2:45, hard limit 3:00)

Record at 1920×1080, browser zoom 100 %, dashboard in the **Control room** theme, **Sound on**
(Voice off, so it does not talk over the narration). No music unless it is your own or
licence-free. Everything on screen is ours or NASA public domain (Earth imagery, Landsat 8
model). Speak at an easy pace: the narration below is about 390 words.

Before recording:
- Boot the QNX VM, deploy, start the ground station (`python3 server.py`), wait for
  "Link: live" and for the baselines to finish learning (about 20 s).
- Open a terminal with an ssh session to the target for scene 2.
- Do one practice run of each fault so you know where the finding appears.

---

## 1. Hook (0:00 to 0:15)

**Screen:** dashboard full screen, Figure 3 (Earth and Landsat 8) visible. Optional title text:
"Orbitrace: live timing forensics for QNX".

**Say:** "In 1997 Mars Pathfinder kept rebooting on Mars. A low-priority task held a lock, a
medium-priority one kept it off the CPU, and the critical bus task missed its deadline.
Engineers needed hours of lab replay to find it. Orbitrace finds it in about a tenth of a
second, on board, while the system keeps running."

## 2. It runs on QNX 8.0 (0:15 to 0:30)

**Screen:** terminal: `ssh root@<target>` then `uname -a` (shows QNX 8.0.0) and
`pidin -p orbitraced` or `pidin | grep -E "orbitraced|attitude|nav_filter"`. Cut back to the
dashboard top bar showing "Link: live, 192.168.122.x".

**Say:** "This is QNX 8.0 on QEMU. Orbitrace runs on the target next to a small satellite
flight software: a 100 hertz attitude loop, navigation, housekeeping, a payload."

## 3. What you are looking at (0:30 to 0:55)

**Screen:** slow scroll: Figure 1 (lanes), Figure 2 (band and dotted worst-case line), Figure 3.
Point the cursor at each as you name it.

**Say:** "Figure 1 is every thread's real CPU time, read from QNX's per-thread clocks. Figure 2
is the attitude loop's response time, its normal band, and the worst case expected once in a
billion jobs, fitted on board. Figure 3 is the satellite on its real orbit: shadow, and the
ground station at Svalbard."

## 4. Fault one: the Pathfinder bug (0:55 to 1:25)

**Screen:** click **Pathfinder inversion**. The alarm tone sounds, the master alarm turns red,
Figure 1 freezes on the finding with the wait-chain arrows. Zoom on the finding card.

**Say:** "I inject the Pathfinder bug. Orbitrace follows the wait chain through the QNX kernel:
attitude control is blocked on the bus server, the server waits on a lock, the lock holder is
starved by the AI payload. Priority inversion, culprit housekeeping logger. It boosts the
holder until it releases the lock, then undoes the boost. No reboot."

## 5. Fault two: a radiation upset (1:25 to 1:50)

**Screen:** click **Radiation upset: runaway**. Show the red ring on the satellite in Figure 3,
the South Atlantic Anomaly outline, then the two findings (CPU hog with reorder, then runaway
with restart). Click **Acknowledge** on the master alarm.

**Say:** "Now a radiation upset, the kind satellites take over the South Atlantic Anomaly. A
flipped bit leaves the navigation filter in a job that never ends. Orbitrace first protects the
control loop, then sees a task stuck ten times longer than normal, using the CPU, and restarts
just that task, before the hardware watchdog would reboot the computer."

## 6. Talking to the satellite (1:50 to 2:15)

**Screen:** wait for "In contact with Svalbard". Click **Are you alive?** and
**Corrupted command**, then disable one event-action row. Show the telecommand log turning
"completed", the corrupted one "rejected, CRC error", and the packet dots on the link.

**Say:** "The ground sees the satellite only during passes. Findings wait on board and come
down as standard CCSDS packets. Commands go up the same way: checked on board, verified with
PUS service 1 reports. A corrupted command is rejected. The automatic responses are a
service 19 table the ground can switch per cause."

## 7. Evidence (2:15 to 2:35)

**Screen:** README on GitHub: the containment table (929 to 108 lost cycles), the campaign
table, then `verify/README.md`.

**Say:** "In blind campaigns it named the right cause in 30 of 30 faults on the latest run,
every radiation upset, with zero false alarms. Containment cut lost control cycles by 88 percent and prevented
every watchdog reset. A model checker verified the containment code and found three real bugs,
now fixed. It also runs next to NASA's core Flight System on QNX."

## 8. Close (2:35 to 2:50)

**Screen:** dashboard, then the repository URL and the licence.

**Say:** "Nothing here is satellite-only. Any QNX system with deadlines, a driver-assistance
pipeline, a surgical robot, a factory controller, gets the same live root cause and the
smallest fix. Orbitrace. Open source, Apache 2.0."

---

## Shot list checklist

- [ ] `uname -a` shows QNX 8.0 on the target
- [ ] "Link: live" in the top bar
- [ ] Pathfinder inversion: tone, master alarm, wait-chain arrows, boost, undo
- [ ] Radiation upset: ring on the satellite, reorder then restart
- [ ] Master alarm acknowledged
- [ ] A pass: telecommand completed, corrupted command rejected, packets on the link
- [ ] README results and the proofs
- [ ] Repository URL on screen at the end
- [ ] Total under 3:00
