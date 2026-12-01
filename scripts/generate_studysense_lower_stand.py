"""Generate 3D-printable STLs for StudySense replacement Lower Stand ("rod"),
Base ("Case"), and Snap-Fit Bottom Cover Plate ("Bottom Plate").

Coordinate frame (matched 1:1 to 02_Neck_and_Head_Pod.stl):
  X = Left / Right (X = 0 symmetry plane)
 -Y = Front (sensor face, 3x LEDs, rod front, Case front toe)
 +Y = Rear (Case rearward extension, 70 deg rear chamfer, USB-C cutout)
 +Z = Up (Z = 0.000 desk plane; Z_mate = 100.000 mm <= 110.0 mm)

Outputs:
  - 3d_model/StudySense_Lower_Stand_and_Case.stl
  - 3d_model/StudySense_Case_Bottom_Plate.stl

Run via:
  /Users/krishnajangid/.local/bin/blender --background --python scripts/generate_studysense_lower_stand.py
"""

import math
import os
import bpy
import bmesh
from mathutils import Vector, Matrix


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(REPO_ROOT, "3d_model")
STAND_CASE_STL = os.path.join(OUT_DIR, "StudySense_Lower_Stand_and_Case.stl")
BOTTOM_PLATE_STL = os.path.join(OUT_DIR, "StudySense_Case_Bottom_Plate.stl")

# Global design constants (all dimensions in mm)
Z_MATE = 100.000
ROD_LEAN_DEG = 5.0
ROD_LEAN_TAN = math.tan(math.radians(ROD_LEAN_DEG))
CASE_REAR_DEG = 70.0
CASE_REAR_INV_TAN = 1.0 / math.tan(math.radians(CASE_REAR_DEG))


def rod_yc(z: float) -> float:
    """Center Y of the 85-deg rearward-leaning rod cross-section at height z."""
    return -4.000 + (z - 30.000) * ROD_LEAN_TAN


def clear_scene() -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)


def rounded_rect_points(cx: float, cy: float, width: float, depth: float, radius: float, segs_per_corner: int = 16):
    """Return 2D CCW points around a rounded rectangle centered at (cx, cy)."""
    hw = width * 0.5
    hd = depth * 0.5
    r = min(radius, hw - 1e-4, hd - 1e-4)
    if r <= 1e-5:
        return [
            (cx + hw, cy + hd),
            (cx - hw, cy + hd),
            (cx - hw, cy - hd),
            (cx + hw, cy - hd),
        ]
    corners = [
        (cx + hw - r, cy + hd - r, 0.0),
        (cx - hw + r, cy + hd - r, math.pi * 0.5),
        (cx - hw + r, cy - hd + r, math.pi),
        (cx + hw - r, cy - hd + r, math.pi * 1.5),
    ]
    pts = []
    for ox, oy, a0 in corners:
        for i in range(segs_per_corner + 1):
            a = a0 + (math.pi * 0.5) * (i / segs_per_corner)
            pts.append((ox + r * math.cos(a), oy + r * math.sin(a)))
    return pts


def create_lofted_rounded_prism(name: str, sections, segs_per_corner: int = 16):
    """Build a watertight manifold solid lofting through (z, cx, cy, w, d, r) sections."""
    bm = bmesh.new()
    rings = []
    for z, cx, cy, w, d, r in sections:
        pts = rounded_rect_points(cx, cy, w, d, r, segs_per_corner=segs_per_corner)
        ring = [bm.verts.new((x, y, z)) for x, y in pts]
        rings.append(ring)

    n = len(rings[0])
    # Side quads
    for k in range(len(rings) - 1):
        r0 = rings[k]
        r1 = rings[k + 1]
        for i in range(n):
            ni = (i + 1) % n
            bm.faces.new((r0[i], r0[ni], r1[ni], r1[i]))

    # Bottom cap (reversed winding -> normal -Z) and top cap (+Z)
    bm.faces.new(list(reversed(rings[0])))
    bm.faces.new(rings[-1])

    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()

    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_box(name: str, x0: float, x1: float, y0: float, y1: float, z0: float, z1: float):
    """Build an axis-aligned manifold box [x0, x1] x [y0, y1] x [z0, z1]."""
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    sx, sy, sz = x1 - x0, y1 - y0, z1 - z0
    cx, cy, cz = 0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)
    for v in bm.verts:
        v.co.x = cx + v.co.x * sx
        v.co.y = cy + v.co.y * sy
        v.co.z = cz + v.co.z * sz
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_cylinder_x(name: str, x0: float, x1: float, cy: float, cz: float, radius: float, segs: int = 64):
    """Build a manifold cylinder along the X axis from x0 to x1."""
    bm = bmesh.new()
    ring0 = []
    ring1 = []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        y = cy + radius * math.cos(a)
        z = cz + radius * math.sin(a)
        ring0.append(bm.verts.new((x0, y, z)))
        ring1.append(bm.verts.new((x1, y, z)))
    for i in range(segs):
        ni = (i + 1) % segs
        bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i]))
    bm.faces.new(list(reversed(ring0)))
    bm.faces.new(ring1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_cylinder_z(name: str, cx: float, cy: float, z0: float, z1: float, radius: float, segs: int = 48):
    """Build a manifold cylinder along the Z axis from z0 to z1."""
    bm = bmesh.new()
    ring0 = []
    ring1 = []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        x = cx + radius * math.cos(a)
        y = cy + radius * math.sin(a)
        ring0.append(bm.verts.new((x, y, z0)))
        ring1.append(bm.verts.new((x, y, z1)))
    for i in range(segs):
        ni = (i + 1) % segs
        bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i]))
    bm.faces.new(list(reversed(ring0)))
    bm.faces.new(ring1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_cone_z(name: str, cx: float, cy: float, z0: float, z1: float, r0: float, r1: float, segs: int = 48):
    """Build a manifold tapered cylinder / cone frustum along Z from z0 (radius r0) to z1 (radius r1)."""
    bm = bmesh.new()
    ring0 = []
    ring1 = []
    for i in range(segs):
        a = 2.0 * math.pi * i / segs
        ca, sa = math.cos(a), math.sin(a)
        ring0.append(bm.verts.new((cx + r0 * ca, cy + r0 * sa, z0)))
        ring1.append(bm.verts.new((cx + r1 * ca, cy + r1 * sa, z1)))
    for i in range(segs):
        ni = (i + 1) % segs
        bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i]))
    bm.faces.new(list(reversed(ring0)))
    bm.faces.new(ring1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_extruded_profile_x(name: str, x0: float, x1: float, yz_pts):
    """Extrude a 2D (y, z) CCW polygon along X from x0 to x1."""
    bm = bmesh.new()
    ring0 = [bm.verts.new((x0, y, z)) for y, z in yz_pts]
    ring1 = [bm.verts.new((x1, y, z)) for y, z in yz_pts]
    n = len(yz_pts)
    for i in range(n):
        ni = (i + 1) % n
        bm.faces.new((ring0[i], ring0[ni], ring1[ni], ring1[i]))
    bm.faces.new(list(reversed(ring0)))
    bm.faces.new(ring1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def create_extruded_profile_y(name: str, y0: float, y1: float, xz_pts):
    """Extrude a 2D (x, z) CCW polygon along Y from y0 to y1."""
    bm = bmesh.new()
    ring0 = [bm.verts.new((x, y0, z)) for x, z in xz_pts]
    ring1 = [bm.verts.new((x, y1, z)) for x, z in xz_pts]
    n = len(xz_pts)
    for i in range(n):
        ni = (i + 1) % n
        bm.faces.new((ring0[i], ring1[i], ring1[ni], ring0[ni]))
    bm.faces.new(ring0)
    bm.faces.new(list(reversed(ring1)))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(obj)
    return obj


def apply_boolean(target_obj, cutter_obj, operation: str = "DIFFERENCE", solver: str = "MANIFOLD") -> None:
    """Apply a Blender boolean modifier and delete the cutter object."""
    bpy.context.view_layer.objects.active = target_obj
    mod = target_obj.modifiers.new(name="Bool", type="BOOLEAN")
    mod.operation = operation
    mod.solver = solver
    mod.object = cutter_obj
    bpy.ops.object.modifier_apply(modifier=mod.name)
    bpy.data.objects.remove(cutter_obj, do_unlink=True)


def build_buzzer_cradle_outer(cy_80: float, cz_80: float):
    """Build support-free outer C-cradle with 45-deg bottom corbels and 45-deg roof apex.

    Extends from X = -18.5 (1.0 mm embedded into -X rod wall) to X = -8.0 (9.5 mm inner depth).
    Below Z = 74.64, each side arm tapers back to X = -17.5 at 45 deg so there are zero
    unsupported overhangs inside the hollow rod.
    """
    bm = bmesh.new()

    # Cross-section in (Y, Z) for the full C-block (before subtracting bore + bottom slot):
    # Outer radius = 8.20 mm around (cy_80, cz_80), with 45-deg pointed roof apex at Z = 80 + 8.2*sqrt(2) = 91.596
    # Wait: let's keep outer wall 1.8 mm outside bore (R_id=6.4 -> R_od=8.2).
    # At 45 deg tangent: Z_apex = 80.0 + 8.2 * math.sqrt(2) = 91.5965
    # Bottom flat of arms sits at Z_arm_bot = 74.64 mm (giving 7.0 mm bottom slot after bore cut).
    r_od = 8.200
    z_arm_bot = 74.640
    z_apex = cz_80 + r_od * math.sqrt(2.0)

    # Trace outer loop in (Y, Z):
    # Right side (+Y): bottom (cy + 8.2, z_arm_bot) -> up to (cy + 8.2, 80) -> arc from 0 to +45 deg -> apex (cy, z_apex) -> arc +135 to 180 deg -> left (-Y) bottom
    pts_full = []
    # Right side bottom to 45 deg
    pts_full.append((cy_80 + r_od, z_arm_bot))
    segs = 12
    for i in range(segs + 1):
        a = (math.pi * 0.25) * (i / segs)
        pts_full.append((cy_80 + r_od * math.cos(a), cz_80 + r_od * math.sin(a)))
    pts_full.append((cy_80, z_apex))
    for i in range(segs + 1):
        a = math.pi * 0.75 + (math.pi * 0.25) * (i / segs)
        pts_full.append((cy_80 + r_od * math.cos(a), cz_80 + r_od * math.sin(a)))
    pts_full.append((cy_80 - r_od, z_arm_bot))

    # Build main sleeve block X = -18.5 .. -8.0
    sleeve = create_extruded_profile_x("BuzzerSleeveRaw", -18.500, -8.000, pts_full)

    # Subtract bottom lead-entry slot (width 7.0 mm -> |Y - cy_80| <= 3.50, Z <= 80.0)
    # Wait: leave the bottom open from Z = 73.0..80.0 only on the inner bore, or cut a 7.0 mm slot
    # BEFORE adding corbels so each arm has its own 45-deg corbel!
    slot_cut = create_box("BuzzerSlotCut", -19.0, -7.5, cy_80 - 3.500, cy_80 + 3.500, 73.0, 81.0)
    apply_boolean(sleeve, slot_cut, "DIFFERENCE")

    # Add two 45-deg support corbels under the two C-arms (one at Y > cy+3.5, one at Y < cy-3.5)
    # At Z = 74.64, arm spans X in [-18.5, -8.0] (9.5 mm protrusion past X=-17.5).
    # Corbel tapers from X = -8.0 at Z = 74.64 down to X = -17.5 at Z = 74.64 - 9.5 = 65.14.
    # Also shift Y slightly with rod lean (or keep within wall bounds; over dZ=9.5mm, rod shifts dY=0.83mm).
    for y0, y1 in [(cy_80 - r_od, cy_80 - 3.500), (cy_80 + 3.500, cy_80 + r_od)]:
        # Build prism in (X, Z) extruded along Y from y0 to y1
        cbm = bmesh.new()
        xz = [
            (-18.500, 64.140),
            (-17.500, 65.140),
            (-8.000, z_arm_bot),
            (-8.000, z_arm_bot + 1.000),
            (-18.500, z_arm_bot + 1.000),
        ]
        r0 = [cbm.verts.new((x, y0, z)) for x, z in xz]
        r1 = [cbm.verts.new((x, y1, z)) for x, z in xz]
        n = len(xz)
        for i in range(n):
            ni = (i + 1) % n
            cbm.faces.new((r0[i], r1[i], r1[ni], r0[ni]))
        cbm.faces.new(r0)
        cbm.faces.new(list(reversed(r1)))
        bmesh.ops.recalc_face_normals(cbm, faces=cbm.faces)
        cmesh = bpy.data.meshes.new("Corbel")
        cbm.to_mesh(cmesh)
        cbm.free()
        cobj = bpy.data.objects.new("Corbel", cmesh)
        bpy.context.collection.objects.link(cobj)
        apply_boolean(sleeve, cobj, "UNION")

    bm.free()
    return sleeve


def build_buzzer_bore_cutter(cy_80: float, cz_80: float):
    """Build Ø12.8 mm inner bore with 45-deg pointed-arch roof + 7.0 mm bottom slot."""
    r_id = 6.400
    z_apex = cz_80 + r_id * math.sqrt(2.0)
    # Full circle from -180 to +45 deg, apex, +135 to 180 deg (or bottom arc)
    pts = []
    segs = 24
    # Bottom half arc from 180 to 360 deg (counter-clockwise in Y,Z)
    for i in range(segs):
        a = math.pi + math.pi * (i / segs)
        pts.append((cy_80 + r_id * math.cos(a), cz_80 + r_id * math.sin(a)))
    # Right arc 0 to 45 deg
    for i in range(12 + 1):
        a = (math.pi * 0.25) * (i / 12)
        pts.append((cy_80 + r_id * math.cos(a), cz_80 + r_id * math.sin(a)))
    pts.append((cy_80, z_apex))
    # Left arc 135 to 180 deg
    for i in range(12 + 1):
        a = math.pi * 0.75 + (math.pi * 0.25) * (i / 12)
        pts.append((cy_80 + r_id * math.cos(a), cz_80 + r_id * math.sin(a)))

    return create_extruded_profile_x("BuzzerBoreCutter", -17.500, -7.000, pts)


def build_case_and_stand():
    """Construct StudySense_Lower_Stand_and_Case.stl."""
    # 1. Case outer shell (Z = 0.0 .. 33.0)
    # Z=0:  62.0 x 92.0,    R=6.0, X in [-31, 31], Y in [-20, 72]      -> center (0, 26.0000)
    # Z=33: 54.0 x 76.9890, R=5.0, X in [-27, 27], Y in [-17, 59.98898] -> center (0, 21.49449)
    case_rear_y33 = 72.000 - 33.000 * CASE_REAR_INV_TAN
    case_depth_y33 = case_rear_y33 - (-17.000)
    case_cy_33 = 0.5 * (-17.000 + case_rear_y33)
    case_outer = create_lofted_rounded_prism(
        "StandAndCase",
        [
            (0.000, 0.000, 26.0000, 62.000, 92.0000, 6.000),
            (33.000, 0.000, case_cy_33, 54.000, case_depth_y33, 5.000),
        ],
        segs_per_corner=16,
    )

    # 2. Rod + flare + top lip outer shell (Z = 31.0 .. 100.0)
    # Embedded from Z=31.0 inside Case (inset 0.05 mm at Z=31 so it stays strictly inside Case outer walls)
    rod_outer = create_lofted_rounded_prism(
        "RodOuter",
        [
            (31.000, 0.000, rod_yc(31.000) + 0.050, 39.800, 25.900, 4.550),
            (33.000, 0.000, rod_yc(33.000), 40.000, 26.000, 4.550),
            (93.000, 0.000, rod_yc(93.000), 40.000, 26.000, 4.550),
            (98.000, 0.000, rod_yc(98.000), 50.000, 30.000, 5.000),
            (100.000, 0.000, rod_yc(100.000), 50.000, 30.000, 5.000),
        ],
        segs_per_corner=16,
    )
    apply_boolean(case_outer, rod_outer, "UNION")

    # 3. Male Alignment Tenon (Z = 99.0 .. 104.0): 29.500 x 17.100, R = 3.550, center (0, +2.3347)
    tenon_outer = create_lofted_rounded_prism(
        "TenonOuter",
        [
            (99.000, 0.000, 2.3347, 29.500, 17.100, 3.550),
            (104.000, 0.000, 2.3347, 29.500, 17.100, 3.550),
        ],
        segs_per_corner=16,
    )
    apply_boolean(case_outer, tenon_outer, "UNION")

    # --- SUBTRACTIONS ---

    # 4. Bottom Cover Recess (Z = 0.0 .. 2.45, 53.2 x 82.8, R = 4.0, center (0, +24.8))
    # Includes 0.5 mm 45-deg entry lead-in chamfer at Z = 0.0 .. 0.5 (54.2 x 83.8 -> 53.2 x 82.8)
    recess_cut = create_lofted_rounded_prism(
        "BottomRecessCut",
        [
            (-0.500, 0.000, 24.800, 55.200, 84.800, 5.000),
            (0.000, 0.000, 24.800, 54.200, 83.800, 4.500),
            (0.500, 0.000, 24.800, 53.200, 82.800, 4.000),
            (2.450, 0.000, 24.800, 53.200, 82.800, 4.000),
        ],
        segs_per_corner=16,
    )
    apply_boolean(case_outer, recess_cut, "DIFFERENCE")

    # 4b. Four Snap Grooves along +/-X walls (Z = 0.95 .. 2.25, to X = +/-27.10, with 45-deg top chamfer Z = 2.25..2.75)
    for sx in (-1.0, 1.0):
        for gy0, gy1 in [(-3.0, 11.0), (39.0, 53.0)]:
            if sx > 0:
                xz = [
                    (26.400, 0.950),
                    (27.100, 0.950),
                    (27.100, 2.250),
                    (26.600, 2.750),
                    (26.400, 2.750),
                ]
            else:
                xz = [
                    (-26.400, 2.750),
                    (-26.600, 2.750),
                    (-27.100, 2.250),
                    (-27.100, 0.950),
                    (-26.400, 0.950),
                ]
            g_cut = create_extruded_profile_y("SnapGroove", gy0, gy1, xz)
            apply_boolean(case_outer, g_cut, "DIFFERENCE")

    # 5. Case Internal ESP32 Chamber (Z = 2.40 .. 30.50, 28.1 mm internal height above Z=2.4 plate):
    # - Z = 2.40 .. 3.90: 45-deg chamfered stop shelf (53.2 x 82.8 -> 50.2 x 79.8) removing Z=2.8 overhang warning
    # - Z = 21.50: 49.000 x 75.956 (X in [-24.5, +24.5], Y in [-14.456, +61.500], R=2.5)
    # - Z = 21.50 .. 30.50: 45-deg flanking roof chamfers outside |X| > 15.5 -> 31.0 mm flat ceiling bridge at Z=30.5
    #   Z=29.50: 33.000 x 73.056 (X in [-16.5, +16.5], Y in [-14.456, +58.600], R=1.5) -> clears 29.0x53.0x25.0 ESP32
    #   Z=30.50: 31.000 x 72.696 (X in [-15.5, +15.5], Y in [-14.456, +58.240], R=1.5) -> 2.50 mm roof & rear wall
    y_front_ch = rod_yc(30.500) - 10.500
    y_rear_215 = 61.500
    y_rear_295 = 58.600
    y_rear_305 = 58.240
    chamber_cut = create_lofted_rounded_prism(
        "CaseChamberCut",
        [
            (2.400, 0.000, 24.8000, 53.200, 82.8000, 4.000),
            (3.900, 0.000, 24.8000, 50.200, 79.8000, 3.500),
            (21.500, 0.000, 0.5 * (y_front_ch + y_rear_215), 49.000, y_rear_215 - y_front_ch, 2.500),
            (29.500, 0.000, 0.5 * (y_front_ch + y_rear_295), 33.000, y_rear_295 - y_front_ch, 1.500),
            (30.500, 0.000, 0.5 * (y_front_ch + y_rear_305), 31.000, y_rear_305 - y_front_ch, 1.500),
        ],
        segs_per_corner=16,
    )
    apply_boolean(case_outer, chamber_cut, "DIFFERENCE")

    # 6. Rod Internal Wire Conduit (Z = 30.45 .. 98.0) + 45-deg throat taper + Tenon Throat (20.5 x 13.8 at (0, +2.65))
    # Z=30.45..32.50: 45-deg flare from 31.0 x 21.0 (matching chamber X=+/-15.5) to 35.0 x 21.0
    # Z=32.50..90.75: 35.000 x 21.000, R = 2.500, centered at (0, rod_yc(Z))
    # Z=90.75..98.00: linear 45-deg internal taper to 20.500 x 13.800 (center 0, +2.650)
    # Z=98.00..105.00: 20.500 x 13.800, R = 2.500, center (0, +2.650)
    conduit_cut = create_lofted_rounded_prism(
        "RodConduitCut",
        [
            (30.450, 0.000, rod_yc(30.450), 31.000, 21.000, 1.500),
            (32.500, 0.000, rod_yc(32.500), 35.000, 21.000, 2.500),
            (90.750, 0.000, rod_yc(90.750), 35.000, 21.000, 2.500),
            (98.000, 0.000, 2.6500, 20.500, 13.800, 2.500),
            (105.000, 0.000, 2.6500, 20.500, 13.800, 2.500),
        ],
        segs_per_corner=16,
    )
    apply_boolean(case_outer, conduit_cut, "DIFFERENCE")

    # 7. Internal Buzzer Cradle on -X rod wall (Z = 65.14 .. 91.60)
    # Unioned AFTER conduit_cut so conduit_cut does not delete the cradle interior!
    cy_80 = rod_yc(80.000)
    cradle_outer = build_buzzer_cradle_outer(cy_80, 80.000)
    apply_boolean(case_outer, cradle_outer, "UNION")

    # 8. Rear USB-C Cutout (+Y rear wall): X in [-8.0, +8.0], Z in [3.5, 14.0], R = 1.5 mm rounded arch
    usb_xz = rounded_rect_points(0.0, 8.750, 16.000, 10.500, 1.500, segs_per_corner=8)
    usb_cut = create_extruded_profile_y("UsbCutout", 59.000, 75.000, usb_xz)
    apply_boolean(case_outer, usb_cut, "DIFFERENCE")

    # 9. Tactile Push-Button (6x6 mm) Mount on Case top deck at (X = +20.6, Y = +36.0)
    # 9a. Solid stepped button boss with 45-deg underside ramp (keeps >= 1.70 mm wall around pocket & clears ESP32)
    btn_x, btn_y = 20.600, 36.000
    btn_boss_xz = [
        (15.600, 28.500),
        (24.800, 19.300),
        (26.500, 19.300),
        (26.500, 32.200),
        (15.600, 32.200),
    ]
    btn_boss = create_extruded_profile_y("BtnBoss", btn_y - 5.000, btn_y + 5.000, btn_boss_xz)
    apply_boolean(case_outer, btn_boss, "UNION")

    # 9b. Underside anti-rotation pocket (6.600 x 6.600 mm -> X in [17.3, 23.9], Y in [32.7, 39.3], up to Z=31.620)
    btn_pocket = create_box("BtnPocket", btn_x - 3.300, btn_x + 3.300, btn_y - 3.300, btn_y + 3.300, 19.000, 31.620)
    apply_boolean(case_outer, btn_pocket, "DIFFERENCE")

    # 9c. Support-free stepped square bridge (eliminates circular-in-square floating cantilever warning)
    # Step 1 (Z=31.60..31.86): 6.600 x 4.400 mm slot bridging Y edges
    btn_step1 = create_box("BtnBridgeStep1", btn_x - 3.300, btn_x + 3.300, btn_y - 2.200, btn_y + 2.200, 31.600, 31.860)
    apply_boolean(case_outer, btn_step1, "DIFFERENCE")
    # Step 2 (Z=31.84..32.25): 4.400 x 4.400 mm plunger opening bridging X edges
    btn_step2 = create_box("BtnBridgeStep2", btn_x - 2.200, btn_x + 2.200, btn_y - 2.200, btn_y + 2.200, 31.840, 32.250)
    apply_boolean(case_outer, btn_step2, "DIFFERENCE")

    # 9d. Chamfered top-deck finger well (Z = 32.200 .. 33.000, Ø10.4 floor -> Ø12.0 top, 0.58 mm membrane)
    btn_well = create_cone_z("BtnFingerWell", btn_x, btn_y, 32.200, 33.500, 5.200, 6.500, segs=48)
    apply_boolean(case_outer, btn_well, "DIFFERENCE")

    # 10. Buzzer Inner Bore (Dia 12.8 mm + 45-deg roof) & Upper Dia 10.0 mm Circular Hole on -X wall at Z = 80.0
    buzzer_bore = build_buzzer_bore_cutter(cy_80, 80.000)
    apply_boolean(case_outer, buzzer_bore, "DIFFERENCE")

    port_10mm = create_cylinder_x("Port10mm", -22.000, -16.500, cy_80, 80.000, 5.000, segs=64)
    apply_boolean(case_outer, port_10mm, "DIFFERENCE")

    # 11. Square Airflow Vents on rod walls (100% support-free <= 3.8 mm bridges)
    # 11a. Front (-Y) and Rear (+Y) faces: 6 holes (3 cols x 2 rows), 3.8 x 3.8 mm
    for zc in (49.000, 55.500):
        yc = rod_yc(zc)
        for xc in (-6.500, 0.000, 6.500):
            # Front (-Y) wall: Y in [yc - 14.5, yc - 9.5]
            vf = create_box("VentFront", xc - 1.900, xc + 1.900, yc - 14.500, yc - 9.500, zc - 1.900, zc + 1.900)
            apply_boolean(case_outer, vf, "DIFFERENCE")
            # Rear (+Y) wall: Y in [yc + 9.5, yc + 14.5]
            vr = create_box("VentRear", xc - 1.900, xc + 1.900, yc + 9.500, yc + 14.500, zc - 1.900, zc + 1.900)
            apply_boolean(case_outer, vr, "DIFFERENCE")

    # 11b. -X face: 6 holes (3 cols x 2 rows), 3.6 x 3.6 mm
    for zc in (47.000, 52.800):
        yc = rod_yc(zc)
        for dy in (-5.800, 0.000, 5.800):
            vx_neg = create_box("VentNegX", -21.500, -16.500, yc + dy - 1.800, yc + dy + 1.800, zc - 1.800, zc + 1.800)
            apply_boolean(case_outer, vx_neg, "DIFFERENCE")

    # 11c. +X face: 9 holes (3 cols x 3 rows), 3.6 x 3.6 mm
    for zc in (47.000, 52.800, 58.600):
        yc = rod_yc(zc)
        for dy in (-5.800, 0.000, 5.800):
            vx_pos = create_box("VentPosX", 16.500, 21.500, yc + dy - 1.800, yc + dy + 1.800, zc - 1.800, zc + 1.800)
            apply_boolean(case_outer, vx_pos, "DIFFERENCE")

    # Snap near-zero Z vertices cleanly to Z = 0.0000 and remove any collinear zero-area boolean triangles
    bpy.context.view_layer.objects.active = case_outer
    bm = bmesh.new()
    bm.from_mesh(case_outer.data)
    for v in bm.verts:
        if abs(v.co.z) < 1e-5:
            v.co.z = 0.0
    bmesh.ops.triangulate(bm, faces=bm.faces, quad_method="BEAUTY", ngon_method="BEAUTY")
    bmesh.ops.dissolve_degenerate(bm, dist=1e-5, edges=bm.edges)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(case_outer.data)
    bm.free()

    return case_outer


def build_bottom_plate():
    """Construct StudySense_Case_Bottom_Plate.stl."""
    # 1. Base Plate: 52.800 x 82.400 x 2.400 mm, R = 3.800 mm, center (0, +24.800)
    plate = create_lofted_rounded_prism(
        "BottomPlate",
        [
            (0.000, 0.000, 24.800, 52.800, 82.400, 3.800),
            (2.400, 0.000, 24.800, 52.800, 82.400, 3.800),
        ],
        segs_per_corner=16,
    )

    # 2. Four side snap tabs on +/-X edges (0.48 mm outward -> X = +/-26.880, 12.0 mm long, Z = 1.05..2.15, 45-deg ramps)
    for sx in (-1.0, 1.0):
        for ty0, ty1 in [(-2.000, 10.000), (40.000, 52.000)]:
            if sx > 0:
                xz = [
                    (26.000, 1.050),
                    (26.400, 1.050),
                    (26.880, 1.530),
                    (26.880, 1.670),
                    (26.400, 2.150),
                    (26.000, 2.150),
                ]
            else:
                xz = [
                    (-26.000, 2.150),
                    (-26.400, 2.150),
                    (-26.880, 1.670),
                    (-26.880, 1.530),
                    (-26.400, 1.050),
                    (-26.000, 1.050),
                ]
            tab = create_extruded_profile_y("SnapTab", ty0, ty1, xz)
            apply_boolean(plate, tab, "UNION")

    # 2b. Four 1.4 mm wide cantilever flexure relief slots behind the snap tabs
    # Front tabs (Y in [-2.0, 10.0]) cantilevered from Y=+17.5 (free tip cut at Y in [-3.4, -2.0])
    # Rear tabs  (Y in [40.0, 52.0]) cantilevered from Y=+32.5 (free tip cut at Y in [52.0, 53.4])
    for sx in (-1.0, 1.0):
        x_in, x_out = (22.800, 24.200) if sx > 0 else (-24.200, -22.800)
        x_edge_a, x_edge_b = (22.800, 27.000) if sx > 0 else (-27.000, -22.800)
        # Front flexure slot
        f_spine = create_box("FlexSpineFront", x_in, x_out, -3.400, 17.500, -0.500, 3.000)
        apply_boolean(plate, f_spine, "DIFFERENCE")
        f_tip = create_box("FlexTipFront", x_edge_a, x_edge_b, -3.400, -2.000, -0.500, 3.000)
        apply_boolean(plate, f_tip, "DIFFERENCE")
        # Rear flexure slot
        r_spine = create_box("FlexSpineRear", x_in, x_out, 32.500, 53.400, -0.500, 3.000)
        apply_boolean(plate, r_spine, "DIFFERENCE")
        r_tip = create_box("FlexTipRear", x_edge_a, x_edge_b, 52.000, 53.400, -0.500, 3.000)
        apply_boolean(plate, r_tip, "DIFFERENCE")

    # 3. Integrated ESP32 Hot-Glue Cradle (expanded to 29.6 x 53.6 mm -> X in [-14.8, +14.8], Y in [+5.0, +58.6])
    # 3a. Raised PCB Standoff Rails moved inboard to X in [+/-7.5, +/-9.5] (clear of soldered pin rows at X~+/-12.7)
    for x0, x1 in [(-9.500, -7.500), (7.500, 9.500)]:
        rail = create_box("StandoffRail", x0, x1, 5.000, 58.600, 2.000, 4.500)
        apply_boolean(plate, rail, "UNION")

    # 3b. Outer Locating Walls (framing 29.6 x 53.6 mm -> X in [-14.8, +14.8], Y in [+5.0, +58.6], Z = 2.0 .. 7.500)
    # Left & Right walls
    for x0, x1 in [(-16.800, -14.800), (14.800, 16.800)]:
        wall = create_box("SideGuide", x0, x1, 3.000, 60.600, 2.000, 7.500)
        apply_boolean(plate, wall, "UNION")
    # Front stop wall (2.0 mm thick: Y = +3.0 .. +5.0)
    front_stop = create_box("FrontStop", -14.800, 14.800, 3.000, 5.000, 2.000, 7.500)
    apply_boolean(plate, front_stop, "UNION")
    # Rear corner stops (|X| in [9.0, 14.8], Y = +58.6 .. +60.6) leaving 18.0 mm USB relief gap (X in [-9.0, +9.0])
    for x0, x1 in [(-14.800, -9.000), (9.000, 14.800)]:
        rstop = create_box("RearCornerStop", x0, x1, 58.600, 60.600, 2.000, 7.500)
        apply_boolean(plate, rstop, "UNION")

    # 4. Front Pry-Notch (10.0 x 3.0 x 1.2 mm at front underside edge: X in [-5.0, +5.0], Y in [-16.4, -13.4], Z in [0.0, 1.2])
    pry_cut = create_box("PryNotchCut", -5.000, 5.000, -17.000, -13.400, -0.500, 1.200)
    apply_boolean(plate, pry_cut, "DIFFERENCE")

    # Snap near-zero Z vertices cleanly to Z = 0.0000
    bm = bmesh.new()
    bm.from_mesh(plate.data)
    for v in bm.verts:
        if abs(v.co.z) < 1e-5:
            v.co.z = 0.0
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bm.to_mesh(plate.data)
    bm.free()

    return plate


def export_stl(obj, filepath: str) -> None:
    """Export only obj as a binary STL."""
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.wm.stl_export(filepath=filepath, export_selected_objects=True, ascii_format=False)


def main() -> None:
    os.makedirs(OUT_DIR, exist_ok=True)
    clear_scene()

    stand_obj = build_case_and_stand()
    export_stl(stand_obj, STAND_CASE_STL)
    print(f"Exported: {STAND_CASE_STL} (verts={len(stand_obj.data.vertices)}, polys={len(stand_obj.data.polygons)})")

    clear_scene()
    plate_obj = build_bottom_plate()
    export_stl(plate_obj, BOTTOM_PLATE_STL)
    print(f"Exported: {BOTTOM_PLATE_STL} (verts={len(plate_obj.data.vertices)}, polys={len(plate_obj.data.polygons)})")


if __name__ == "__main__":
    main()
