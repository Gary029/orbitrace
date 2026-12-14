# Orbitrace demo video: 2:30 script (v2)

Target length: 2:30 (hard limit 3:00; judges stop watching at 3:00). Narration is about 330
words at a calm pace. Everything is recorded on the **live QNX target**: the dashboard in the
browser, plus one terminal for scene 2. Scene 6 is the GitHub page.

**Record each scene as its own clip** and join them in editing: the satellite is in contact
with the ground only 25 s of every 90 s orbit, so scene 5 means waiting for a pass, and you can
cut the wait.

---

## Before you record (15 minutes)

1. **Free port 8080.** If the replay ground station is still running in a PowerShell window,
   close it (Ctrl+C).
2. **Window 1: the QNX target.** Skip this if the VM is already running.
   ```powershell
   wsl -d Ubuntu-22.04 -u root
   ```
   ```bash
   cd /mnt/c/Users/marve/orbitrace && source scripts/env.sh && bash scripts/image.sh run
   ```
   Leave it open.
3. **Window 2: start Orbitrace and the flight software on the target.**
   ```powershell
   wsl -d Ubuntu-22.04 -u root
   ```
   ```bash
   cd /mnt/c/Users/marve/orbitrace && source scripts/env.sh
   ssh root@$(bash scripts/image.sh ip) sh /data/orbitrace/bin/target-run.sh start
   ssh root@$(bash scripts/image.sh ip)
   ```
   You are now on the QNX target. Type `clear`. This window is scene 2; set its font to 18 pt.
4. **Window 3: the live ground station.**
   ```powershell
   wsl -d Ubuntu-22.04 -u root
   ```
   ```bash
   cd /mnt/c/Users/marve/orbitrace && python3 ground/server.py
   ```
   Open http://localhost:8080 in Chrome, zoom **100%**. The top bar must say **Link: live**.
   Wait **60 seconds** so every task finishes learning its normal timing.
5. In the dashboard's Alarms panel: **Sound on**, **Voice off** (it would talk over you).
6. **Practise each fault once** (Pathfinder inversion, Radiation upset: runaway) so you know
   where the finding appears. The Pathfinder fault needs the payload, which is off in eclipse:
   inject it when Figure 3 does **not** say "In Earth's shadow".
7. Windows **Do Not Disturb** on. Record 1920x1080 with Xbox Game Bar (**Win+Alt+R**) or OBS,
   with system sound (for the alarm tones) and your microphone.

---

## Scene by scene

### 1. The problem (0:00–0:15)
**Screen:** the dashboard, scrolled so Figure 3 (Earth and Landsat 8) is in view. Let it move.

> "In 1997, Mars Pathfinder kept rebooting on Mars. The critical task was late, but it wasn't
> the problem. A low-priority task held a lock it needed. Finding that took engineers hours of lab replay.
> Orbitrace finds it in a tenth of a second, on board, while the system keeps running."

### 2. Real QNX 8.0 (0:15–0:27)
**Screen:** window 2 (the target). Type:
```sh
uname -a
pidin | grep -E "orbitraced|attitude|nav_filter"
```
Then cut to the dashboard top bar showing **Link: live**.

> "This is QNX 8.0 on QEMU. Orbitrace runs on the target, beside a small satellite flight
> software: a 100 hertz control loop, navigation, housekeeping and an AI payload."

### 3. The Pathfinder bug, live (0:27–0:57)
**Screen:** scroll to the top. Click **Pathfinder inversion**. The tone sounds, the master alarm
turns red, Figure 1 freezes with the wait-chain arrows. Move the cursor slowly along the
finding card: culprit, chain, action.

> "I inject the Pathfinder bug. Attitude control is late. Orbitrace asks the QNX kernel who
> it's waiting on, and follows the chain: the bus server, then a lock, then the lock holder,
> housekeeping, starved by the AI payload. It boosts the holder until it lets go of the lock,
> then puts it back. No reboot. The watchdog never fires."

### 4. A radiation upset (0:57–1:22)
**Screen:** click **Acknowledge** on the master alarm. Click **Radiation upset: runaway**. Show
the red ring on the satellite in Figure 3 and the South Atlantic Anomaly outline, then the two
findings in the feed (CPU hog, then runaway with restart).

> "Over the South Atlantic Anomaly, radiation flips bits. Here one leaves the navigation filter
> stuck in a job that never ends. Orbitrace protects the control loop first, then sees a task
> ten times past its normal time, burning CPU, and restarts that task alone, before the
> watchdog would reboot the whole computer."

### 5. Talking to the satellite (1:22–1:45)
**Screen:** wait until Figure 3 says **In contact with Svalbard** (cut the wait). Click
**Are you alive?**, then **Corrupted command**. Show the telecommand log: one "completed", one
"rejected, CRC error", and the packet dots travelling the link in Figure 3.

> "The ground only sees the satellite during passes. Findings wait on board and come down as
> standard CCSDS packets. Commands go up the same way, and every one is verified. A corrupted
> command is rejected on board."

### 6. The evidence (1:45–2:12)
**Screen:** https://github.com/Gary029/orbitrace in the browser. Scroll slowly: the
**At a glance** table, the containment chart, then **verify/README.md**.

> "In blind tests it named the right cause in 30 of 30 faults, with zero false alarms.
> Containment cut lost control cycles by 88 percent and stopped every watchdog reset. And a
> model checker verified the containment code: it never throttles a critical task, and every
> action is undone. It found three real bugs on the way, all fixed."

### 7. Close (2:12–2:28)
**Screen:** back to the dashboard, Figure 3 moving. Optional end card: the repository address.

> "Nothing here is satellite-only. A car's camera pipeline, a surgical robot, a factory
> controller: any QNX system with deadlines gets the root cause, live, and the smallest fix.
> Orbitrace. Open source, on GitHub."

---

## If something goes wrong on the day

- **Top bar says "replay of a recorded session", or nothing updates:** the replay server still holds port 8080.
  Close it, restart window 3, reload the page.
- **Pathfinder inversion shows no finding:** the satellite was in eclipse (payload off) or the
  baselines were still learning. Wait 30 seconds and click again.
- **A different first finding appears for the radiation upset (CPU hog):** that's expected;
  the runaway restart follows within a second. Keep recording.
- **Short on time:** cut scene 5. Keep 1, 2, 3, 4 and 6.
- **No QNX VM on the day:** the replay (`python ground/server.py --replay
  ../docs/replay/orbitrace-session.jsonl.gz`) shows scenes 1, 3, 4, 5 and 6 from a real recorded
  QNX session, but the fault buttons are off. Then say "a recorded session" instead of
  "I inject".

## Upload

- YouTube, **Public** (the rules require public; Unlisted is not enough). No music unless you
  made it or it is licence-free; everything on screen is ours or NASA public domain.
- Title: *Orbitrace: live timing forensics for satellite flight software on QNX 8.0*
- Description: https://github.com/Gary029/orbitrace and one line: "Finds the real cause of a
  missed deadline on QNX 8.0, live, and contains it without a reboot."
- Paste the link into the Devpost video field, and send it to me to add to the README and
  `docs/submission/devpost.md`.
- Check it plays while signed out, and that it's under 3:00.
