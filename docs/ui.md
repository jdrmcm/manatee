# UI look

The pages and player panels are glass with deep sea water in it, over
the environment. The UI follows a TV layout: large rounded cards, pill
buttons, grouped lists, clear type and short eased motion. Everything
stays easy to hit with a ray and to reach with the stick.

## Look

`src/ui/style.*` holds the drawing: surfaces, the page, controls, rows,
switches, cards and the hover, focus and press states. Widgets call it;
the values are tokens in `src/ui/theme.h`.

- **Glass**: pages and panels show the world behind them blurred,
  darkened and tinted a cool blue, with faint light from above instead
  of a milky layer, so they read dark over a bright sky. Rims are lit
  from the top and shadows are soft.
- **Controls** are neutral glass, Play included. Hover and focus light a
  glow round the item instead of a brighter fill, and focus is a white
  ring in a glow of the accent. Toggles are switches.
- **Accent**: only in small places: progress, check marks, a switch that
  is on, the chosen tab's glowing underline and the focus glow.
- **Wells**: text fields and the keyboard's tray are sunk into the
  glass, darker than the page, lit along the bottom edge. Keys are
  lighter glass that glow under the ray; the confirm key is the accent.
- **Rows** in lists, comments and downloads share one highlight: a glow
  and a pale platter under the ray.
- **Type**: group headings and the view menu's captions are small
  capitals. Body copy (overviews, biographies) uses a cool light grey
  token, `textCopy`, like the other text levels.
- **Artwork** keeps its color: backdrops on detail pages and the home
  hero get a dark scrim from the text side, the top and the bottom, and
  fade into the page only at the very bottom; posters and cards get a
  thin lit edge and no sheen.

Panels are compositor layers, so nothing can blur what the compositor
draws behind them. The glass is faked (`gfx/backdrop_pass.*`): before a
panel redraws, a small texture (a twelfth of the panel's size) gets the
panorama looked up in the direction from the eye through each point of
the panel, from a coarse mip level with 24 taps spread over about 7
degrees, then darkened, bright parts most, so white text keeps its
contrast: over the Lakeside sky white text measures 7:1 or better and
dim text about 4.5:1. Where the
screen is behind a panel it comes out as dark smoke. The panel draws
that texture as its background. The app makes it again when the
environment, the passthrough level, the eye or the panel moves by more
than a few centimetres. Over Void the glass is a dark grey.

The screen layer blends while it shows pages (round corners, the world
behind); video stays opaque.

## Tokens

`src/ui/theme.h` holds every value the widgets draw with. Pages and panels
read them; nothing else picks its own colors or timings.

- **Colors** (`Theme`): opaque shades of the page, panels and popups
  (they stand in where there is no backdrop and set the text contrast),
  grouped lists and their separators, three text levels (text, dim,
  faint), red for actions that remove or sign out (`danger`) and red
glass for the one button that quits (`dangerFill`, overlay mode's
Quit), glass fills for controls, tiles and wells, the glow round a
  lifted item, the focus ring, the sheen and the press flash. The accent
  comes from Settings (`setAccent`, Lagoon by default) with its shades;
  it marks the chosen value, a switch that is on, progress and live
  states, and little else.
- **Radii**: 40 px for panels, 22 px for cards, groups and tiles, 18 px
  for rows; buttons are full pills or circles.
- **Spacing**: steps of 4, 8, 12, 16, 24, 32 and 48 px. Pages keep 96 px
  at the sides.
- **Type** (`ui::type`): panels use 20, 24 and 28 px; pages use 21, 24,
  26, 30, 52 and 64 px (`browse::look` names them for the pages). 20 px is
  the floor on panels and 21 px on pages, from the 26 px per degree rule
  in [architecture.md](architecture.md) (Comfort).
- **Elevation**: a resting shadow (for cards and the filled buttons) and
  a lifted one (hover and focus).
- **Motion** (`ui::motion`): hover, focus and press chase their targets
  with time constants of 35 to 60 ms (settled in 0.1 to 0.2 s); a press
  pulse runs 0.24 s; page moves 0.26 s. No overshoot.

Blending happens in linear light, where a little transparency shows a
lot: translucent fills use small alphas.

## States

Every control draws its state the same way, through the helpers in
`ui/widgets.h` (`lookOf`, `liftedRect`, `drawElevation`, `drawSheen`,
`drawFlash`, `drawFocusRing`):

- **Hover** (the ray on it) is the main highlight: the control scales up
  a little (cards 5%, buttons 4%, rows 1%), a pale glow grows round it,
  its rim brightens and a soft shadow grows under it.
- **Focus** from the stick or keys lifts it the same way and adds a thin
  white ring just outside it, in a glow of the accent.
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
  brighter glass (Play), `quiet` is bare until pointed at (transport and
  track buttons), selected is the brightest glass.
- `ActionButton` (pages): Primary (brighter glass), Secondary and Pill
  (quiet glass), Tab (bare until chosen, then an underline in the
  accent), Choice (brighter glass when chosen).
- `Tile` (the view menu): an icon in a round well, a title and its value;
  the well fills with the accent when the switch is on; a chevron when it
  opens a list; artwork in place of the icon for the environment.
- `ListItem`: a row in a picker list with a check on the chosen one.
- `Row` and `Group`: a grouped list as in TV settings. A row has a title,
  an optional line under it, and a value on the right: a chevron where it
  opens a list or a page, a switch (the accent when on), the
  title itself for an action (Sign out in red). A group draws the rounded
  surface, the heading above it and a note under it.
- `Card` (pages): artwork with a thin lit edge that lifts with a glow
  and shadow under the ray; a ring for keyboard focus.
- `MetaRow` (pages): a line of chips: text, a dimmer text ("Ends at"),
  the rating in an outline, badges (4K, Dolby Vision), a star score, and
  Rotten Tomatoes and IMDb marks drawn from shapes. On detail pages faint
  dots sit between the facts.
- `ChoiceCard` (the welcome page and the signed-out home): a large
  tile with an icon in a round well, a title and a line under it; the
  icon takes the accent as it lifts.
- `CardRow`, `FactColumn` and `LinkTile` (detail and person pages): a
  titled row of cards; a heading over label and value pairs; a link as a
  small QR code that lifts like a card and opens large.
- The Files page's still (`files_screen.cpp`): a 480x270 well under the
  places with the picture whole in it, then its length and size, then the
  file's whole name, up to five lines. It fades in over the last one
  (0.2 s); a faint film icon shows where there is no picture. It fades out
  on a folder. The places scroll when there are more than three, so the
  still keeps its room.
- `ScrubBar`: a thin track that thickens under the ray, a thumb that
  appears with it, the time in a small dark bubble with the preview above.

## Player panels

The player's panels keep a fixed size in view, like a remote, whatever
the screen's size or distance: they are drawn at 32 px per degree
(`kPanelPxPerDegree` in `app/app.cpp`), so 20 px captions are 0.63
degrees and 24 px labels 0.75 degrees. The controls are about 23 by 5
degrees, the view menu about 21 by 12.

So the screen keeps a size that holds them: its width in view stays
between 30 and 100 degrees (`ScreenManipulator::kMinAngle` and
`kMaxAngle`, measured as a flat screen's width seen from the head). At 30
degrees the controls (about 24) still fit over the picture; at 100 the
bottom of a 16:9 picture lies 34 degrees below its middle, so what hangs
under it stays in reach. Corners, the stick, scripts and saved
placements stop at the limits. A screen pushed further away than its
smallest size allows grows to keep 30 degrees; one pulled in too close
shrinks to keep 100.

The controls over the bottom of the picture hold the bar, the time gone
and the time left under its ends with the chapter between them, and one
row: audio and subtitles on the left, back 10 s, Play (largest)
and forward 10 s in the middle, comments and 3D and 180/360 (goggles) on
the right. On a picture too
narrow to hold them (less than 1.2 times their width) they hang under
the screen instead, with the view menu under them. On a picture so tall
that its bottom lies more than 22 degrees below its middle they stop at
22 degrees over the picture. The view menu, the dock, Quit and the badge
stay under the screen in every case.

The view menu (the quick bar) under the screen has two captioned groups
of four tiles, two by two. View: the environment (its picture and name,
opens the picker), passthrough, brightness with its own minus and plus,
night. Screen: shape (flat or curved), placement (Follow, Lock, Pinned
in turn), plane mode and Reset screen. A tile with its own minus and
plus keeps them at its right end; its name and value take the room left
and cut with an ellipsis if they must, so the buttons never leave the
tile. In overlay mode the first row is one wide Background dim tile
(name and value on the left, minus and plus at the right end, the
normal title size) in place of environment and passthrough, then
Brightness and Night, and the hand dock shows on every page and
with the controls, so the laser alone reaches everything. There the dock
holds Back and Menu, and a Quit button shows with it under the lower
right corner: a red pill with a power sign and "Quit". A press held
0.5 s quits, while a lighter red sweeps across the pill from the left
(`Button::holdSeconds`); letting go early or moving off drains it, and a
plain click does nothing. Dock and
Quit mirror each other: each is flush with its edge of the screen, or
pushed out past the quick bar (and the controls, when they hang under
the screen) by the same rule. Each keeps its angular size where it is
and turns toward the head; on a curved screen it sits on the curve.

Reset screen sits last, in the corner furthest from where focus lands.
It brings the screen back to the default size and distance (2.8 m wide
at 2.4 m), centered in front of the head, level and facing it, with no
roll, keeping its shape and the placement mode. Screen and anchor glide
there in about half a second. For six seconds after, the tile reads
Undo reset and puts the screen back where it was; grabbing the screen or
changing the placement mode ends the offer.

A 180 or 360 degree video has no screen: the controls and the view menu
float in front of the viewer, subtitles on a dark panel above them. The
environment, passthrough, shape, placement and Reset screen tiles are off
and read Not for 180/360. The 3D and 180/360 menu starts with Auto, which
names what the app found and where. Under it are two switches of three,
Video type (Flat, 180°, 360°) and 3D (Off, Side by side, Top and bottom),
and for 3D the toggles Half-size pictures (flat only) and Swap eyes.

The environment picker is a grid of pictures, three to a row, with the
name under each and an accent check and ring on the current one.

## Handles

The screen's handles follow SteamVR's own panels: a thin grey pill
centred under the screen (the grab bar: press and drag to move the
screen) and a thin rounded bracket just outside each corner (drag to
resize). A moved screen keeps its distance from the hand; the stick up
or down pushes or pulls it. At rest they are grey (#B4B8C0) at 60%;
under the ray one turns solid white and grows a little. They fade in while a pointer is on the
screen and out after it rests. The same handles show in both modes.

The turn handle beyond each screen corner is a thin arc that shows only
while the ray is on that corner's bracket or on the arc itself, and
grows and turns white when the ray is on it. Each 15 degree step
plays a faint tick on the controller.
