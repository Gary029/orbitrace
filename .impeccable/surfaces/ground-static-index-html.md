---
version: 1
slug: "ground-static-index-html"
primary_target: "ground/static/index.html"
related_targets: []
---

Scope: ground/static/index.html, the Orbitrace ground station. Mode: Operate.
Audience: satellite flight-software engineers and operators, and QNX judges watching a 1080p demo video (weighted equally).
Task: see a critical task at risk, who caused it, and what was done, from one screen; inject demo faults; switch advise-only; undo.
Constraints: vanilla HTML/CSS/JS, no network fonts or CDNs, keep element ids used by server.py; live data over SSE; honest link-lost, advise-only and template-report states; never colour alone.

## Direction contract

THESIS: the live system drawn the way real-time papers draw a schedule (lanes per thread, hatched execution, release arrows up, deadline arrows down), refusing the category's dark panel-grid observability dashboard.
OWN-WORLD: white figure ground, black ink, hairline grey grid; execution as diagonal-hatched blocks; releases in blue, deadlines and misses in red, risk amber, containment green; Helvetica-style system sans with tabular figures; captions set like figure captions.
STORY: the visitor sees one lane go late, sees which other lane was holding the CPU or the lock, reads the finding beneath, and watches the contained lane fall back into its budget.
FIRST VIEWPORT: top status line (link, mission mode, containment mode, watchdog margin, incidents, monitor CPU); Figure 1, full width, schedule of one lane per flight thread (nine) over the last 250 ms with release up-arrows and missed-deadline down-arrows on attitude_ctl, numbered incident rules, and the open finding's wait chain drawn lane to lane; Figure 2, response time per job over 20 s with the deadline rule; Table 1, rate groups with utilisation against the rate-monotonic bound; right column Space link strip, then Findings, newest open; controls row (fault injector, containment) under the table, below the fold at 900px, in view at 1080px.
FORM: Scheduling Diagram, position 1 on the ordered list (IMPECCABLE'S PICK), seed:f398c13d0c9e6965.
FINISH: unreviewed and undocumented is unfinished; this build ends with the finish review, the verdict, DESIGN.md, and every shipping raster carrying its provenance
