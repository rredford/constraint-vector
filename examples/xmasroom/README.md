# Christmas room: designing for colouring in Inkscape

`xmasroom.cov` is a room with a Christmas tree, lights, gifts and a frosty window, drawn in Constraint
Vector (436 elements, 1098 constraints, fully constrained, 10 groups). `xmasroom.svg` is its plain export;
`xmasroom-coloured.svg` and `xmasroom.png` are the same export coloured in Inkscape.

Constraint Vector draws lines, not colours. Colouring happens in Inkscape, and the SVG export
prepares for it: every area enclosed by lines is written as its own closed shape, ready to fill.
This guide explains how those shapes are made, so you can draw in a way that gives the shapes you want.

## How the export makes shapes

Export (File → Export…, Ctrl+E) with **"Enclosed areas as shapes to colour"** ticked (on by default;
`cv-export --no-areas` turns it off). In the SVG:

- Each **group** becomes an SVG group (an Inkscape layer). Groups are written in the order of the
  Groups list; **later groups are drawn on top**.
- Inside each group, the **shapes come first (underneath)** and the **lines on top**. Shapes are
  white, with no outline: click one and pick a colour. Because fills and lines are separate, you
  can restack, hide or recolour fills without touching the lines.
- Shapes are found **per group, from that group's own lines only**. Lines in other groups never
  cut a shape.

Within a group, the rules are:

1. **Lines cut where they join.** A join is where a line, arc or curve *ends*: a corner, or an end
   touching another line (a T-joint). The tree's tiers end on each other's arcs, so each tier is a
   shape of its own. A line across a rectangle, ending on both sides, splits it in two.
2. **Lines that just cross don't cut.** Where two outlines cross without either ending there, each
   stays whole and the two shapes overlap: two overlapping circles give two round shapes, not three
   pieces. The bigger shape is drawn underneath.
3. **Lines that lead nowhere make no shape.** A stroke that doesn't close anything (a branch, a
   crease, a lone line) stays a line only.
4. **Something inside a shape, but not touching it, is a hole in it.** An ornament drawn inside a
   tier but not touching it is cut out of the tier, so each keeps its own colour.
5. **Construction geometry and texts never make or cut shapes.** Use construction lines freely for
   guides.
6. **Mixed cases.** If a line joins at one end but crosses at the other (the window's middle column
   ends on the frame but crosses the pane edges), there is no single right answer. Parts not inside
   a clean outline are then cut at every line, so some pieces may be smaller than you intended.

## Designing for a good export

- **One group per thing you colour separately and per layer of depth.** Background, tree, trunk,
  ornaments, each gift, window parts: put them in groups and order the Groups list from back to
  front (drag a group in the list, or use the ▲ / ▼ buttons under it; Ctrl+Up / Ctrl+Down).
- **Overlapping objects belong in different groups.** Two gift boxes that overlap in one group are
  cut where their lines cross each other's ends. In separate groups, each is filled whole (this room
  moves the long gift into its own group, `overlapgift`).
- **Want a cut where lines cross?** Split the line there (Split tool). That makes a join.
- **Don't want a cut?** Make sure lines only cross there, or move one of them to another group.
- **Close your shapes.** A gap between two ends that "almost" meet leaves a shape open. Constrain
  them coincident; a fully constrained drawing has no accidental gaps.
- **Check before colouring:** open the exported SVG in Inkscape and click around. Each click selects
  the shape that will take the colour.

## What happened in this room

The groups were reordered (drag them in the Groups list, or use ▲ / ▼) so the list runs from back to
front. The export gives 86 shapes and 45 light dots:

| Group | Shapes | Notes |
|---|---|---|
| `background` | 3 | walls and ceiling, cut by the corner lines |
| `treetrunkandbase` | 2 | trunk and base, behind the tree |
| `tree` | 4 | one per tier: each tier's lines end on the next tier's arcs |
| `treestuff` | 20 | the star topper and the ornaments with their caps, on the tree |
| `xmaslights` | 0 | points (exported as dots) spaced along construction arcs and lines; coloured red, blue, yellow and green in Inkscape |
| `gifts` | 27 | boxes and ribbons, cut where their lines end on each other |
| `overlapgift` | 9 | the long gift, right in front of the other gifts so both fill whole |
| `icebergcolumn` | 16 | the sky, the snow, the icicles and the support column outside |
| `windowframe` | 5 | the frame's four sides |
| `windowbackground` | 0 | the window cross, drawn on top: its edges are construction lines, so it adds lines but no shapes |

The window first needed restacking by hand in Inkscape, because its panes, frame and column joined
in some places and only crossed in others (rule 6). Split into groups (outside, frame, cross) and
put in order, it exports ready to colour. Points come out as dots one line width across; resize or
recolour them in Inkscape, or draw small circles instead to get a fill shape per light.
