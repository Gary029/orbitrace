# Product

<!-- impeccable:product-schema 1 -->

## Platform

web

## Users

Two audiences, weighted equally (confirmed by the author, 2026-12-10):

- **Satellite flight-software engineers and mission operators** watching a QNX 8.0 flight
  computer during integration tests or operations. Their job: notice that a critical periodic
  task is at risk, see which thread caused it and what was done about it, without being
  real-time experts.
- **QNX Global Hackathon judges** (QNX engineers and product leads) watching a demo video
  under three minutes at 1080p. Their job: understand in seconds that a fault happened, the real
  culprit was named, and the system recovered without a reboot.

## Product Purpose

Orbitrace is live timing forensics for QNX 8.0. On the target it detects deadline risk before a
miss, follows the wait chain through the kernel to the thread that actually caused the delay,
contains that thread (sporadic CPU budget, priority boost, supervised restart) and saves a
black-box trace. The ground station (this dashboard) shows each critical task's timing live,
every incident with its wait chain and action, and an incident report per verdict.
Success: the operator can tell what happened and what was done from one screen.

## Positioning

The late task is usually not the guilty one. Orbitrace names the thread that is, on board and
while the system keeps running, using QNX-specific kernel visibility (procfs thread state,
per-thread CPU clocks, message-passing wait chains). Existing tools record or analyse traces
afterwards.

## Operating Context

- Ground station: `ground/server.py` (Python standard library) on a host PC, receiving 10 Hz UDP
  telemetry and verdicts from the target; viewed in a desktop browser, often screen-recorded.
- Demo flow: faults are injected from the dashboard (AI spike, Pathfinder inversion, slow
  server, drift); a blind campaign of 30 random faults is scored separately.
- Vocabulary: task, job, deadline, response time, at risk, verdict, culprit, wait chain, lock
  holder, containment, advise only, black box, incident.

## Capabilities and Constraints

- Vanilla HTML/CSS/JS in one file, no build step, no network fonts or CDNs (the target network
  and judges' machines may be offline).
- Live data arrives by Server-Sent Events; the page must stay correct when data stops (link lost).
- Element ids and JS behaviour of the current page are relied on by the server API.
- The incident report comes from Claude when credentials exist, else from a template; the page
  must say which.

## Evidence on Hand

- Measured on QNX 8.0 / QEMU: blind campaigns 29/30 and 28/30 correct, heartbeat 491 ns per job,
  monitor 3.3% of one core (docs/results/). Telemetry in the demo is synthetic, not OPS-SAT.
- No customers, testimonials, flight heritage or certification: none may be implied.

## Product Principles

1. The culprit is the headline: every incident leads with who caused it, not who was late.
2. Show evidence, not adjectives: samples agreeing, CPU share, the chain itself.
3. Calm until it matters: normal operation reads quiet; risk and incidents are unmistakable.
4. Honest state: link lost, advise-only mode, template reports and missing data are shown as such.

## Accessibility & Inclusion

Status must never rely on colour alone (video compression and colour-blind viewers); text labels
accompany every colour state. Readable at 1080p video scale.
