"""One-piece case for the Waveshare ESP32-S3-Touch-LCD-5B. Makes one_piece.stl and one_piece.step.

    pip install cadquery
    python case/one_piece.py

The screen drops in from the front. Four M2.5 screws through the back pull it down onto a foam
gasket, and posts stop it at the right squeeze. Nothing is glued, so it comes out again. It fits in
a panel, or in a U bracket on the lugs behind it. Sizes are in mm, seen from the front, from the
middle of the case; z is 0 at the back of the rim, where it meets the panel's gasket.
"""
import os
import cadquery as cq

# The board, from Waveshare's drawing
GLASS = (127.7, 87.45, 0.7)
STANDOFFS = [(x, y) for x in (-55.5, 55.5) for y in (30.98, -32.02)]
STANDOFF_DEPTH = 14.02            # from the front of the glass
USB = (-0.5, 11.6)                # the USB socket sticks out past the display: middle and width

TOUCH_CABLE = (39.2, 16, -40.9)   # it bulges below the display: middle, width and how far down

# Same as the two-part case, so they swap: the panel's hole and screws, connector and breather
RIM, RIM_FRONT = (139, 100), 5.5
BODY, BACK = (131, 92), -17.3
PANEL_SCREWS = [(x, y) for x in (-65.6, 65.6) for y in (-46.1, 46.1)]
CONNECTOR, BREATHER = (-3, 22, 15.5), (-33, 21, 12.2)

PAN_HEAD = (6, 1)                 # M3 pan head: its recess's width and depth. Flat, so it can't split the rim
INSERT = (6.4, 11)                # M5 heat-set insert, 9.5 long: its hole's width and depth
LUG = (12, 12.5)                  # width, and length along the insert
LUG_BACK = 4                      # how far behind the case the insert's middle is
NAME = "Kelpie custom"

WALL = 3
FOAM_GAP = 1.4                    # 2 mm foam, squeezed by 30%
POCKET = 0.6                      # gap around the glass
OPENING = (122.4, 77.6, -0.4)       # inside the ledge the glass sits on; the last is its middle
SCREW_GRIP = 3.1                  # plastic under each M2.5 x 8 screw's head


def box(w, h, top, bottom, r, y=0):
    b = cq.Workplane().workplane(offset=bottom).center(0, y).rect(w, h).extrude(top - bottom)
    return b.edges("|Z").fillet(r)


def cyl(x, y, d, top, bottom):
    return cq.Workplane().workplane(offset=bottom).center(x, y).circle(d / 2).extrude(top - bottom)


ledge = RIM_FRONT - GLASS[2] - FOAM_GAP
floor = BACK + WALL
post = RIM_FRONT - STANDOFF_DEPTH

case = box(*RIM, RIM_FRONT, 0, 4).faces(">Z").edges().fillet(0.4)
case = case.union(box(*BODY, 1, BACK, 8).faces("<Z").edges().fillet(1.2))
case = case.cut(box(GLASS[0] + 2 * POCKET, GLASS[1] + 2 * POCKET, 9, ledge, 4 + POCKET))
case = case.cut(box(OPENING[0], OPENING[1], 9, -1, 0.8, OPENING[2]))
case = case.cut(cq.Workplane().box(4, USB[1], 14).translate((60.1, USB[0], 4)))
case = case.cut(cq.Workplane().box(TOUCH_CABLE[1], 5, 14).translate((TOUCH_CABLE[0], TOUCH_CABLE[2] + 2.5, 4)))

# Hollow behind the ledge, which slopes out to the walls
inside = [BODY[0] - 2 * WALL, BODY[1] - 2 * WALL]
case = case.cut(box(*inside, -3, floor, 5).faces("<Z").edges().fillet(1.5))
case = case.cut(cq.Workplane().workplane(offset=-3.01).rect(*inside).workplane(offset=3.01)
                .center(0, OPENING[2]).rect(OPENING[0], OPENING[1]).loft())

for x, y in STANDOFFS:
    case = case.union(cyl(x, y, 10.5, post - SCREW_GRIP + 1, floor - 1)).union(cyl(x, y, 7, post, floor - 1))
for x, y in STANDOFFS:
    case = case.cut(cyl(x, y, 3, 0, BACK - 1)).cut(cyl(x, y, 7, post - SCREW_GRIP, BACK - 1))
for x, y in PANEL_SCREWS:
    case = case.cut(cyl(x, y, 3.4, 9, -1)).cut(cyl(x, y, PAN_HEAD[0], 9, RIM_FRONT - PAN_HEAD[1]))

# The lugs are solid and outside the sealed part, so the inserts can't leak
for side in (-1, 1):
    face = cq.Workplane(cq.Plane((side * BODY[0] / 2, 0, BACK - LUG_BACK), (0, 1, 0), (-side, 0, 0)))
    lug = face.circle(LUG[0] / 2).extrude(LUG[1])
    foot = cq.Workplane().box(LUG[1], LUG[0], LUG_BACK + 1.5).translate((side * (BODY[0] - LUG[1]) / 2, 0, BACK - LUG_BACK / 2 + 0.75))
    case = case.union(lug.union(foot)).cut(face.circle(INSERT[0] / 2).extrude(INSERT[1]))

case = case.cut(cyl(*CONNECTOR, 0, BACK - 1)).cut(cyl(*BREATHER, 0, BACK - 1))
x, y, d = BREATHER                # a taper for its O-ring
case = case.cut(cq.Workplane().workplane(offset=BACK).center(x, y).circle(d / 2 + 1.05).workplane(offset=1.8).circle(d / 2).loft())

back = cq.Workplane(cq.Plane((-3, -1.5, BACK), (-1, 0, 0), (0, 0, -1)))
case = case.union(back.text(NAME, 6.5, 0.6, font="Inter", kind="bold"))

if __name__ == "__main__":
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "one_piece")
    assert case.val().isValid() and case.solids().size() == 1
    cq.exporters.export(case, out + ".step")
    cq.exporters.export(case, out + ".stl", tolerance=0.02, angularTolerance=0.1)
    b = case.val().BoundingBox()
    print(f"{b.xlen:.1f} x {b.ylen:.1f} x {b.zlen:.1f} mm, {case.val().Volume() / 1000:.1f} cm3")
