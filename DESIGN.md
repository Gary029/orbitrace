---
name: Orbitrace ground station
description: Live timing forensics for QNX 8.0, drawn as a real-time scheduling diagram.
colors:
  ink: "#111315"
  ink-2: "#4a5057"
  ink-3: "#6b7178"
  rule: "#d9dcdf"
  rule-2: "#eceef0"
  wash: "#f5f6f7"
  paper: "#ffffff"
  release: "#1f5fae"
  miss: "#c42b23"
  risk: "#9a5a00"
  ok: "#2c6a49"
typography:
  display:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "26px"
    fontWeight: 700
    lineHeight: 1.15
    letterSpacing: "-0.02em"
  headline:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "19px"
    fontWeight: 600
    letterSpacing: "-0.01em"
  title:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "18px"
    fontWeight: 700
    letterSpacing: "-0.01em"
  body:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "15px"
    fontWeight: 400
    lineHeight: 1.45
    fontFeature: "tnum"
  data:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "14px"
    fontWeight: 600
    fontFeature: "tnum"
  caption:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "13px"
    fontWeight: 400
  label:
    fontFamily: "TeX Gyre Heros, Helvetica Neue, Helvetica, Arial, sans-serif"
    fontSize: "12.5px"
    fontWeight: 400
    fontFeature: "tnum"
rounded:
  none: "0px"
  button: "3px"
spacing:
  xs: "6px"
  sm: "8px"
  md: "12px"
  lg: "18px"
  xl: "24px"
  gutter: "28px"
  gutter-narrow: "16px"
components:
  button:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    typography: "{typography.data}"
    rounded: "{rounded.button}"
    padding: "6px 12px"
  button-hover:
    backgroundColor: "{colors.wash}"
    textColor: "{colors.ink}"
  button-pressed:
    backgroundColor: "{colors.ink}"
    textColor: "{colors.paper}"
  button-disabled:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink-3}"
  button-small:
    typography: "{typography.caption}"
    padding: "4px 10px"
    rounded: "{rounded.button}"
  figure-frame:
    backgroundColor: "{colors.paper}"
    rounded: "{rounded.none}"
  finding-tag:
    backgroundColor: "{colors.miss}"
    textColor: "{colors.paper}"
    rounded: "{rounded.none}"
    height: "18px"
  finding-culprit:
    textColor: "{colors.ink}"
    typography: "{typography.display}"
  status-stat:
    textColor: "{colors.ink-2}"
    typography: "{typography.data}"
---

# Design System: Orbitrace ground station

## Overview

**Creative North Star: "The Scheduling Diagram"**

The live system is drawn the way real-time scheduling papers draw a schedule: one lane per thread, diagonal-hatched execution blocks, release arrows pointing up, missed-deadline arrows pointing down, set in black ink on white paper with a hairline grey time grid. The page is a printed figure that happens to update ten times a second. It refuses the category's dark panel-grid observability dashboard: there are no tiles, no cards, no glow, no gauges. Figures are numbered and titled ("Figure 1. ..."), and the prose under them is set like a figure caption.

Density is high but calm. Normal operation is black, white and grey; colour enters only as signal (a release, a miss, a risk, a containment), and the deadline red is the colour that leads. The structure is carried by rules (1.5px ink for the frames that matter, 1px grey for everything else), never by fills or shadows. Every colour state is paired with a word, because video compression and colour-blind viewers both erase hue.

**Key Characteristics:**
- White paper, black ink, hairline grey grid; flat, no shadows, no rounded panels.
- Execution drawn as diagonal hatching, not solid fills.
- Four signal colours with fixed meanings; red leads, the others support.
- One sans family (TeX Gyre Heros, served locally) with tabular figures everywhere.
- Numbered figures with titles and captions; findings lead with the culprit's name.

## Colors

An ink-on-paper neutral scale carrying four signal colours, each bound to one scheduling meaning. The CSS custom properties are the single source: the canvas colour table is read from them (`readTheme()`), so the figures switch with the page.

### Two themes, one system
- **Control room** (default, `data-theme="dark"`): the same tokens inverted for a dim operations room, so Figure 3's view of space sits in the page instead of punching a hole in it. Paper `#0e1217`, ink `#e7eaed`, ink-2 `#b2b9c0`, ink-3 `#8e969e`; signals lifted to stay legible on dark (release `#74a7ec`, miss `#ff6b5e`, risk `#e3a548`, ok `#62c28e`). Structural frames drop to `--frame` `#3d4650` so borders stop competing with data; button strokes keep `--frame-2` `#79828c`; lane baselines use `--lane`. Text on a red tag uses `--on-miss` (dark on light red).
- **Report style** (`?theme=light` or the top-bar button, remembered in localStorage): the original ink-on-paper figures, for print and reading.
- Every rule below applies to both: no glow, no gradients, one red that shouts, a word beside every colour.

### Primary
- **Figure Ink** (ink): text, figure frames, the 1.5px structural rules, button strokes, the hatched execution blocks, wait-chain arrows and the pressed-button fill. The system's voice.

### Secondary
- **Deadline Red** (miss): missed-deadline arrows, the deadline rule in Figure 2, finding rules and numbered finding tags, the late task in a finding's subline, the culprit/server role on a lane label, link-lost state. The only colour allowed to shout.

### Tertiary
- **Release Blue** (release): release up-arrows on the critical task, the focus ring, the frozen-window tint in Figure 2 (release at 10% alpha). Means "time starts here" and "you are here".
- **Risk Amber** (risk): the 70% at-risk rule and its dots, the risk word beside Figure 1, the advise-only mode, report-disagreement warnings. Means "watch this", never "failed".
- **Containment Green** (ok): the live link square, actions taken against a culprit, boosted or sporadic priority on a lane label. Means "Orbitrace acted" or "healthy".

### Neutral
- **Paper** (paper): page and canvas ground, button rest fill, the text on red finding tags.
- **Secondary Ink** (ink-2): status labels, figcaptions, finding sublines, wait-chain list items, control-group headings.
- **Tertiary Ink** (ink-3): axis labels, table headers, notes, metadata, idle risk word, free locks, disabled button text.
- **Hairline** (rule): major time-grid lines, lane baselines' grey separators, section dividers between controls and reports, the main column split.
- **Faint Hairline** (rule-2): minor time-grid lines and Figure 2's horizontal grid.
- **Wash** (wash): button hover only.

### Named Rules
**The Signal Binding Rule.** Each signal colour has exactly one meaning: blue is release, red is deadline/miss/culprit, amber is risk, green is containment or health. A colour is never reused decoratively or for a second meaning.

**The Word Beside Every Colour Rule.** No state is carried by hue alone: every red, amber or green mark has a text label next to it (a role word on the lane, "deadline", "at risk, 70%", "Action:", "lost 4 s ago").

**The Quiet Normal Rule.** With no incident in view the page is ink and grey plus blue release ticks; red appears only when something is late.

## Typography

**Display Font:** TeX Gyre Heros (with Helvetica Neue, Helvetica, Arial, sans-serif)
**Body Font:** TeX Gyre Heros (same stack)

**Character:** A single Helvetica-class grotesque, regular and bold, served from the ground station itself (no network fonts). It reads like the typesetting of a conference paper's figures: neutral, tight, numeric. Tabular figures are on for the whole page so live numbers do not jitter.

### Hierarchy
- **Display** (700, 26px, 1.15, -0.02em): the culprit's thread name at the top of each finding. Used once per finding, nowhere else.
- **Headline** (600, 19px, -0.01em; 17px under 640px): figure titles ("Figure 1. ...") and the Findings column heading.
- **Title** (700, 18px, -0.01em): the product name in the status line, with its descriptor in 400 Secondary Ink.
- **Body** (400, 15px, 1.45): page default; finding cause sentences in 600.
- **Data** (600, 14px): status values, buttons, statistics table values, risk word, action lines; their labels sit beside in 400 Secondary Ink.
- **Caption** (400 or 600, 13px): figcaptions (max 110ch), control-group headings, lane names on the canvas (700).
- **Label** (400, 12.5px): canvas axis ticks and sub-labels, table headers, notes (max 46ch), metadata; 600 for finding tags and wait-chain labels on the canvas.

### Named Rules
**The One Family Rule.** One sans family in two weights does all the work; hierarchy comes from size and weight steps, not from a second face.

**The Tabular Figures Rule.** All numbers are set with tabular figures (in CSS and on canvas, which shares the same font stack) so live values hold their columns.

**The Figure Caption Rule.** Every chart is a numbered figure with a sentence-case title stating what, where and over what window, followed by a caption that includes its key (inline swatches) and how to read it.

## Layout

Two columns on desktop: the figures column (fluid, minmax(0, 1fr), padded 18px 28px 24px) and a Findings column fixed at 400px, separated by a 1px hairline. The Findings column is sticky and scrolls on its own beneath the status line. The status line runs full width above both, a baseline-aligned row of label/value pairs separated by 28px gaps and closed by a 1.5px ink rule.

Figure 1 (the schedule) is 330px tall and spans the figures column; Figure 2 (response time) is 150px. The canvas reserves a lane-label gutter of 30% of its width, clamped to 118 to 196px, and divides its time axis into ten 25 ms steps (labels thin to every 50 ms when steps fall under 56px). Controls sit under the figures in a three-part row (fault injector, containment, shared locks) with 28px gaps and a hairline above.

At 1100px and below the layout becomes one column: Findings moves under the figures, loses its stickiness, and gains a 1.5px ink rule above; the controls stack. At 640px and below the side gutters drop from 28px to 16px, figure titles drop to 17px and Figure 1 to 320px; on the canvas, lane sub-labels drop the priority and keep only the role.

Spacing steps observed: 6, 8, 12, 18, 24 and 28px; 8px between buttons and between a figure head and its canvas.

## Elevation & Depth

Flat. There are no shadows anywhere; depth is conveyed by rules and by the figure frame. The only layering is functional: canvas text labels sit on a 94% white box so they stay legible over hatching and grid, and the frozen window in Figure 2 is tinted with Release Blue at 10% alpha.

### Named Rules
**The Rule, Not Fill Rule.** Separation is a line: 1.5px Figure Ink for structure that matters (status line base, each finding, buttons, the stacked Findings column), 1px Figure Ink for figure frames, 1px Hairline for secondary division. Never a shadow, never a tinted panel.

## Shapes

Square by default: figure frames, finding tags, swatches, the link-status square (8px) and every divider have sharp corners. The only radius is a barely softened 3px on buttons. Form language comes from the scheduling diagram: hatched blocks with stepped tops (height = CPU share per 2 ms slot), vertical arrows with open chevron heads (up for release, down for a miss), dashed vertical rules for findings and for "pre-empts"/"runs ahead of" relations, solid arrows for waits, and a 3px dot marking the origin of each wait-chain arrow.

## Components

### Buttons
Plain, outlined, typeset: a button is a word in a box.
- **Shape:** gently squared (3px radius), 1.5px Figure Ink stroke.
- **Default:** Paper fill, Figure Ink text, Data type (600, 14px), padding 6px 12px.
- **Hover / Active / Focus:** hover fills with Wash; active nudges down 1px; focus shows a 2px Release Blue outline offset 2px.
- **Pressed (toggle):** Figure Ink fill with Paper text, used for Freeze while the figure is held (label changes to "Resume", aria-pressed set).
- **Disabled:** Tertiary Ink text, Hairline stroke, Paper fill.
- **Small:** "Show in Figure 1" inside findings, 13px, padding 4px 10px.

### Status line
Label/value pairs in Data type: label in 400 Secondary Ink, value in 600 Figure Ink. The link value is preceded by an 8px square in Containment Green, or Deadline Red with red text when the link is lost. Advise-only mode turns the mode value Risk Amber.

### Figures (signature)
A titled head (Headline type, with the risk word and Freeze button aligned right), a canvas framed in 1px Figure Ink on Paper, a one-line finding sentence beneath, then a figcaption in Caption type with inline SVG swatches (14 x 12px) for hatching, release and miss. On the canvas: lane names 13px 700 Figure Ink (Deadline Red when the lane plays a role in the open finding), sub-labels 12.5px Tertiary Ink (Containment Green when boosted or sporadic); grid lines alternate Hairline and Faint Hairline; time labels end in "now" or "frozen".

### Finding tag (signature)
A Deadline Red rectangle, 18px tall, with "Finding N" in Paper 12.5px 600, attached to a dashed red vertical rule at the moment of detection (1.8px for the open finding, 1.2px otherwise). In Figure 2 it reduces to the bare number in red, and is dropped when findings crowd within 26px.

### Wait chain (signature)
Lane-to-lane vertical arrows in Figure Ink (1.8px), starting at a dot on the waiting lane and ending in an open chevron on the lane it waits on, each labelled on a white box in 12.5px 600 ("waits for reply", "blocked on telemetry_lock"). Pre-emption is dashed.

### Finding
Each finding starts with a 1.5px Figure Ink rule, then the culprit's name in Display type, a subline ("Finding N · cause · **late task late X ms**" with the lateness in Deadline Red), the probable cause in 600, the numbered wait chain in Secondary Ink, the action line (Containment Green when acted, Secondary Ink when not), metadata in Label type, the small Show button, and the incident report under a Hairline with its source named. Older findings collapse to a disclosure row: bold number in a 36px column, then "cause: culprit".

### Rate-group table (Table 1)
A numbered table titled like a figure. A 1px Figure Ink rule above, Hairline under the header row, Faint Hairline between rows; headers 12.5px Tertiary Ink, values 14px right-aligned with tabular figures, task names left in 600 with a "critical" tag in Label type. Rows are ordered by period, fastest first. A critical task at risk turns its row Deadline Red. Beneath, one Caption-type note on utilisation against the rate-monotonic bound; a broken priority order is stated in Deadline Red, in words. Under 640px values do not wrap, and the share and deadline columns and the critical tag drop.

### Figure 3, mission view (3D)
The page's one dark element, by the user's choice: real space inside a figure frame like any other (1px Figure Ink border, numbered title, caption below). three.js renders Landsat 8 (NASA model) on its real orbit (SGP4) over NASA day and night imagery lit by the real Sun, with a thin atmosphere at the limb and stars; it is the only place light, glow and photographs are allowed, because they show the scene as it is, not decoration. Everything drawn over it stays in the page's vocabulary: Label and Caption type in white or 72% white with a dark text shadow, Release Blue (lightened to #8fbaff for the dark ground) for contact and the commanded boresight, a light red (#ff6b5e) for a breach, the yellow of the ground-station marker as its only accent. Anything not to scale says so in words: "time ×66", "illustrative, drawn ×40". Under 640px the two views stack. It draws only while on screen, at most 30 frames a second.

### Motion
Motion explains a change of state and never loops for attention. Figure 1 and Figure 2 slide to a held moment over 420ms (ease-out cubic); a new finding or escalation arrives once (260ms, opacity and 6px rise); colour changes take 220ms; the contact arc and the requirement circle ease over 250 to 300ms; the pointing marker follows a 140ms exponential ease; the Earth turns slowly while live and stops when held. prefers-reduced-motion removes all of it.

### Space link
Above Findings. A 44px strip from -60 s to +120 s: Faint Hairline ground, pass windows as Release Blue at 18% with a 1px Release Blue outline, now as a 1.5px Figure Ink rule. One Caption-type line beneath: in pass or not, time left or until the next pass, what waits on board, what has been downlinked. Each finding carries one Label-type line, Release Blue once downlinked ("Downlinked in pass N, X s after detection"), Tertiary Ink while on board.

### Escalation
Heads the Findings feed for 60 s: a 1.5px Deadline Red rule, "Safe mode requested" in Headline size (19px) 700 Deadline Red, the reason in 600, and a Label-type line stating that the mission's mode manager decides.

## Do's and Don'ts

### Do:
- **Do** draw execution as diagonal hatching in Figure Ink with a 1.2px outline and a stepped top, never as a solid colour bar.
- **Do** keep each signal colour to its one meaning: Release Blue for releases and focus, Deadline Red for deadlines, misses and culprits, Risk Amber for at-risk, Containment Green for actions and health.
- **Do** put a text label beside every coloured state.
- **Do** number and title every chart as a figure and give it a caption with an inline key.
- **Do** lead every finding with the culprit's name in Display type (26px, 700).
- **Do** separate with rules (1.5px ink for structure, 1px hairline otherwise) and keep surfaces white.
- **Do** keep the CSS custom properties and the canvas colour table identical.

### Don't:
- **Don't** build a dark dashboard, tiles, cards or panel grids; this is a figure on paper.
- **Don't** add shadows, glows, gradients or tinted panels.
- **Don't** round anything beyond the 3px button corner.
- **Don't** introduce a second typeface or load fonts from the network.
- **Don't** use red for anything that is not late, missed or culpable.
