---
name: Brain
description: A desktop search field, memory list and interactive 3D and 2D maps.
colors:
  paper: "#ffffff"
  ink: "#152e4b"
  muted: "#506884"
  accent: "#175cc9"
  edge: "#dce6f0"
  map: "#eef6ff"
  recall: "#e55512"
typography:
  display:
    fontFamily: "system-ui, sans-serif"
    fontSize: "24px"
    fontWeight: 700
  heading:
    fontFamily: "system-ui, sans-serif"
    fontSize: "21px"
    fontWeight: 600
  title:
    fontFamily: "system-ui, sans-serif"
    fontSize: "15px"
    fontWeight: 600
  body:
    fontFamily: "system-ui, sans-serif"
    fontSize: "14px"
    fontWeight: 400
  excerpt:
    fontFamily: "system-ui, sans-serif"
    fontSize: "13px"
    fontWeight: 400
  label:
    fontFamily: "system-ui, sans-serif"
    fontSize: "12px"
    fontWeight: 400
rounded:
  control: "7px"
  row: "10px"
  search: "12px"
spacing:
  small: "8px"
  button: "14px"
  inset: "24px"
components:
  button-primary:
    backgroundColor: "{colors.accent}"
    textColor: "{colors.paper}"
    rounded: "{rounded.control}"
    height: "34px"
  button-secondary:
    backgroundColor: "{colors.paper}"
    textColor: "{colors.ink}"
    rounded: "{rounded.control}"
  search:
    height: "44px"
    rounded: "{rounded.search}"
  memory-row:
    height: "104px"
    rounded: "{rounded.row}"
  settings-tab:
    height: "43px"
  recall-status:
    height: "34px"
    backgroundColor: "{colors.paper}"
  memory-map:
    backgroundColor: "{colors.map}"
---
# Design System: Brain

## Overview

**Creative North Star: "Route Atlas"**

Brain opens with the search field focused above the full memory map. Typing a query, choosing a topic or clicking Browse reveals the list beside the map. Opening a dot directly keeps the list hidden.

A pale, folded 3D cortex carries memories across both hemispheres. Nearby points suggest shared meaning when local vectors are available. Fine lines lead from margin labels to colored dots. During a recall, a second ring and a brief message identify what Brain returned. The map can turn toward a hidden result or recall. Dragging takes priority.

In 2D, leave more space between groups than between connected dots. Hover brings direct connections into focus while live recalls and selections stay visible. Starting at 125% zoom, show clickable titles where they fit around the dots and links. Keep sealed titles out of these automatic labels.

**Key Characteristics:**

- Search has the first keyboard focus.
- Topic colors connect the list and the map.
- Activity, review and maintenance stay off the main canvas.

## Colors

Use **ink** (#152e4b) on **paper** (#ffffff) for primary reading, **muted** (#506884) for excerpts and **edge** (#dce6f0) for dividers. **Accent blue** (#175cc9) marks focus and primary actions. **Ice blue** (#eef6ff) surrounds the model. **Recall orange** (#e55512) pairs with a ring and a label.

**The Recall Rule.** Use a double ring and a source label for a live recall. A search match has a single ring in its topic color.

## Typography

Qt uses the system UI font. Keep the 24 px bold wordmark compact. The 21 px semibold map heading and 15 px semibold memory titles anchor the page. General text is 14 px. Use 13 px for the two-line excerpt and 12 px for dates. Keep note content in plain text.

## Layout

The default window is 1150 × 742 with a minimum of 990 × 650. A 76 px toolbar spans the window. When visible, the list takes roughly a third of the width with a 330 px minimum. Keep a 24 px text inset. Settings keeps section navigation visible on the left, with a content column up to 740 px wide.

## Elevation & Depth

Flat controls use one-pixel dividers and colored fills without shadows. Directional lighting and depth shading belong to the brain surface. Keep labels legible over the map with an opaque ice blue backing.

## Shapes

Use 7 px corners on buttons, 10 px for selected list rows and 12 px for search. Round markers sit on thin, curved connectors. The recall indicator uses concentric circles.

## Components

- **Search** has a 44 px leading inset for the magnifier. Focus changes the pale fill to white and the border to accent blue. Escape clears the query.
- **Buttons** use 14 px side padding. Primary actions darken on hover and press. Secondary actions use a pale blue hover. Disabled buttons use 45% opacity.
- **Memory rows** fit a topic, date, title, excerpt and checkbox within 104 px. Hover lightly tints the row. A checkmark confirms selection. Keyboard focus adds a blue edge.
- **Composer** keeps the writing area and formatting toolbar inside one focus border. File rows sit below the editor. Up to three stay visible before the list scrolls. Privacy and Save stay in view.
- **Settings** opens on Controls with Pause Brain above the per-agent Recall, Learn and Auto-save switches. A pale blue fill marks the current section. Inline controls reveal auto-save choices, recent runs and folder rules on demand.
- **Memory map** keeps the 3D and 2D switch beside zoom and reset. Dragging rotates the cortex or pans the flat graph. Both views use the same topic colors. Clicking a label filters the list. Clicking a dot opens the corresponding note. Live recall status lasts 4.2 seconds.

## Do's and Don'ts

### Do:

- **Do** keep the 44 px search field visible beside the main actions.
- **Do** pair each 8 px topic dot in the list with a name.
- **Do** provide a list route to every saved memory.

### Don't:

- **Don't** fill an empty map with example memories.
- **Don't** treat screen distance as an exact similarity score.
- **Don't** require a visit to Activity before searching.
