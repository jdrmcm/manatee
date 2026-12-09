# UI look

The pages and player panels follow a TV look: calm dark surfaces, large
rounded cards, pill buttons, grouped lists, clear type and short eased
motion. Everything stays easy to hit with a ray and to reach with the
stick.

## Styles

`MATINEE_STYLE` picks one of five looks at start-up; they are concepts
side by side, to choose one from. `src/ui/style.*` holds the drawing
that differs: surfaces, the page, controls, rows, switches, cards and
the hover, focus and press states. Widgets call it; the tokens below
change with the style (`setStyle`).

- **tide** (the default): Glass with deep sea water in it. The frosted
  world behind is darkened and tinted a cool blue, with faint light from
  above instead of a milky layer, so it reads dark over a bright sky.
  Rims are lit from the top and shadows are soft. Every button is neutral
  glass, Play included; hover and focus light a glow round the item
  instead of a brighter fill, and focus is a white ring in a glow of the
  accent. The accent shows only in small places: progress, check marks,
  a switch that is on, the chosen tab's glowing underline and the focus
  glow. Group headings are small capitals. Artwork keeps its color:
  backdrops on detail pages and the home hero get a dark scrim from the
  text side, the top and the bottom, and fade into the page only at the
  very bottom; posters and cards get a thin lit edge and no sheen.
- **current**: the look described in the rest of this page.
- **glass**: frosted glass over the environment. Pages and panels show
  the world behind them blurred, darkened and a little richer, with
  grain, a lit rim brighter at the top and soft shadows. Controls are
  lighter glass on the glass; the main action is glass tinted with the
  accent; hover brightens the glass and its rim. Toggles are switches.
- **ocean**: deep teal at the top of the page fading to near black, light
  from above and faint patches of it over everything. Controls are
  rounded rectangles; hover and focus light a glow round the item and
  its edge instead of filling it. The main action is aqua with dark
  text; tabs underline with a glowing bar; headings are pale aqua, group
  headings small capitals.
- **floating**: no panels. Content floats over a soft dark haze that
  fades out toward the screen's edges; text carries a soft shadow;
  artwork fades out by its own alpha. Buttons are an icon and a label
  with no fill until the ray brings up a glass backing; the main action
  has its icon in an accent disc. Headings are small spaced capitals.

Panels are compositor layers, so nothing can blur what the compositor
draws behind them. Glass and Tide fake it (`gfx/backdrop_pass.*`): before a panel
redraws, a small texture (a twelfth of the panel's size) gets the
panorama looked up in the direction from the eye through each point of
the panel, from a coarse mip level with 24 taps spread over about 7
degrees, then darkened so white text keeps its contrast. Where the
screen is behind a panel it comes out as dark smoke. The panel draws
that texture as its background. The app makes it again when the
environment, the passthrough level, the eye or the panel moves by more
than a few centimetres. Over Void the glass is a dark milky grey.

The screen layer blends while it shows pages in the new styles (round
corners, and the world behind for tide, glass and floating); video stays
opaque.

## Tokens

`src/ui/theme.h` holds every value the widgets draw with. Pages and panels
read them; nothing else picks its own colors or timings.

- **Colors** (`Theme`): the page (near black), panel surfaces (opaque, a
  little lighter at the top than at the bottom, with a hairline border),
  popups (a shade lighter), grouped lists and their separators, three text
  levels (text, dim, faint), control fills at rest and under the ray, the
  light primary fill with dark text, the focus ring, the sheen and the
  press flash. The accent comes from Settings (`setAccent`) with its
  shades; it marks the chosen value, a switch that is on, progress and
  live states, and little else.
- **Radii**: 36 px for panels, 18 px for cards, groups and tiles, 14 px
  for rows; buttons are full pills or circles.
- **Spacing**: steps of 4, 8, 12, 16, 24, 32 and 48 px. Pages keep 96 px
  at the sides.
- **Type** (`ui::type`): panels use 20, 24 and 28 px; pages use 21, 24,
  26, 30, 52 and 64 px (`browse::look` names them for the pages). 20 px is
  the floor on panels and 21 px on pages, from the 26 px per degree rule
  in [architecture.md](architecture.md) (Comfort).
- **Elevation**: a resting shadow (for Play and the light buttons) and a
  lifted one (hover and focus).
- **Motion** (`ui::motion`): hover, focus and press chase their targets
  with time constants of 35 to 60 ms (settled in 0.1 to 0.2 s); a press
  pulse runs 0.24 s; page moves 0.26 s. No overshoot.

Blending happens in linear light, where a little transparency shows a
lot: panels stay opaque, and translucent fills use small alphas.

## States

Every control draws its state the same way, through the helpers in
`ui/widgets.h` (`lookOf`, `liftedRect`, `drawElevation`, `drawSheen`,
`drawFlash`, `drawFocusRing`):

- **Hover** (the ray on it) is the main highlight: the control scales up
  a little (cards 6%, buttons 5%, rows 1%), its fill brightens, a soft
  shadow grows under it and a light sheen runs down from its top.
- **Focus** from the stick or keys lifts it the same way and adds a thin
  ring just outside it.
- **Press** dips it 4% and brightens it. A click or the confirm key
  starts a pulse (`Node::trigger`): a 50 ms dip that eases back over
  190 ms, so a short press is still seen.

Scrolling lists clip only along their scroll, so a row, pill or card
that grows under the ray keeps its sides.

A pointer click focuses what it lands on without showing focus
(`FocusManager::setPointerFocus`): the button goes back to rest as soon
as the ray leaves it. Focus shows again on the next stick or key step.
Focus set from code (a popup opening on its current item) keeps whichever
state the last input left.

## Widgets

- `Button` (player panels): round icon buttons and pills. `primary` is
  light with a dark glyph (Play), `quiet` is bare until pointed at
  (transport and track buttons), selected fills with the accent.
- `ActionButton` (pages): Primary (light pill, dark text), Secondary and
  Pill (quiet frosted fill), Tab (bare until chosen), Choice (accent when
  chosen).
- `Tile` (the view menu): an icon in a round well, a title and its value;
  the well fills with the accent when the switch is on; a chevron when it
  opens a list; artwork in place of the icon for the environment.
- `ListItem`: a row in a picker list with a check on the chosen one.
- `Row` and `Group`: a grouped list as in TV settings. A row has a title,
  an optional line under it, and a value on the right: a chevron where it
  opens a list or a page, On or Off for a switch (On in the accent), the
  title itself for an action (Sign out in red). A group draws the rounded
  surface, the heading above it and a note under it.
- `Card` (pages): artwork that lifts with a sheen and shadow under the
  ray; a ring for keyboard focus.
- `MetaRow` (pages): a line of chips: text, a dimmer text ("Ends at"),
  the rating in an outline, badges (4K, Dolby Vision), a star score, and
  Rotten Tomatoes and IMDb marks drawn from shapes. On detail pages faint
  dots sit between the facts.
- `CardRow`, `FactColumn` and `LinkTile` (detail and person pages): a
  titled row of cards; a heading over label and value pairs; a link as a
  small QR code that lifts like a card and opens large.
- `ScrubBar`: a thin track that thickens under the ray, a thumb that
  appears with it, the time in a small dark bubble with the preview above.

## Player panels

The controls over the bottom of the picture hold the bar, the time gone
and the time left under its ends with the chapter between them, and one
row: audio and subtitles on the left, back 10 s, Play (largest, light)
and forward 10 s in the middle, comments on the right.

The view menu (the quick bar) under the screen has two captioned rows of
tiles. View: the environment (its picture and name, opens the picker),
passthrough, brightness with its own minus and plus, night. Screen:
shape (flat or curved), placement (Follow, Lock, Pinned in turn) and
plane mode.

The environment picker is a grid of pictures, three to a row, with the
name under each and an accent check and ring on the current one.

## Turn handles

The turn handle beyond each screen corner is a thin arc that shows only
while the ray is on that corner's bracket or on the arc itself, and
thickens and takes the accent when the ray is on it. Each 15 degree step
plays a faint tick on the controller.
