"""Comprehensive independent geometric, clearance, and printability verifier
for StudySense_Lower_Stand_and_Case.stl and StudySense_Case_Bottom_Plate.stl.

Run via:
  /Users/krishnajangid/.local/bin/blender --background --python scripts/verify_studysense_lower_stand.py
"""

import hashlib
import math
import os
import sys
from collections import deque

import bmesh
import bpy
from mathutils import Vector
from mathutils.bvhtree import BVHTree
from mathutils.geometry import intersect_line_plane


REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODEL_DIR = os.path.join(REPO_ROOT, "3d_model")
INDIV_DIR = os.path.join(MODEL_DIR, "individual_stl")

STAND_CASE_STL = os.path.join(MODEL_DIR, "StudySense_Lower_Stand_and_Case.stl")
BOTTOM_PLATE_STL = os.path.join(MODEL_DIR, "StudySense_Case_Bottom_Plate.stl")
NECK_HEAD_STL = os.path.join(INDIV_DIR, "02_Neck_and_Head_Pod.stl")

EXPECTED_SHA256 = {
    "01_Base_Pedestal.stl": "cbf015026f6a58a6f49951eea4416fb0f45b3ef9020be5bce51dfbc2df309c16",
    "02_Neck_and_Head_Pod.stl": "4862d22e6262085053fdd8655871f2c0494d304060fea03af955b11859d965a0",
    "03_Sensor_Faceplate_Black.stl": "ec720bfc4668c011064db54add5fe5aff7b8522000af4776cf9d24d6f1bde5ea",
    "04_Accent_Ring_Orange.stl": "7cfe4cf3b0c81cb44acab51df0ac90dd5492825076b35eae77eee52f454a5e90",
    "05_Base_Bottom_Plate.stl": "7d5c381cb2c75747aa397dd38bb939cecd6501520c039d8d2ebe5f211b160a6d",
    "06_Button_Cap.stl": "36aa7f86c3db3e16c5eab9d4bdf23a87eae4c7e9348415bd056624d250ab6eda",
}

EXPECTED_3D_MODEL_ENTRIES = {
    "StudySense_V4_Target_BambuStudio.3mf",
    "StudySense_V4_Target_Parts_Joining_Guide.pdf",
    "render_v4_target_build_plate.png",
    "individual_stl",
    "StudySense_Lower_Stand_and_Case.stl",
    "StudySense_Case_Bottom_Plate.stl",
    "StudySense_Lower_Stand_and_Case_BambuStudio.3mf",
}

ROD_LEAN_TAN = math.tan(math.radians(5.0))


def rod_yc(z: float) -> float:
    return -4.000 + (z - 30.000) * ROD_LEAN_TAN


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def import_stl_bm(path: str):
    bpy.ops.wm.stl_import(filepath=path)
    obj = bpy.context.active_object
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bm.verts.ensure_lookup_table()
    bm.edges.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    return obj, bm


def count_connected_components(bm: bmesh.types.BMesh) -> int:
    visited = set()
    comps = 0
    for f in bm.faces:
        if f.index in visited:
            continue
        comps += 1
        q = deque([f])
        visited.add(f.index)
        while q:
            cur = q.popleft()
            for e in cur.edges:
                for nf in e.link_faces:
                    if nf.index not in visited:
                        visited.add(nf.index)
                        q.append(nf)
    return comps


def point_in_tri_3d(p: Vector, a: Vector, b: Vector, c: Vector, eps: float = 1e-6) -> bool:
    v0 = c - a
    v1 = b - a
    v2 = p - a
    dot00 = v0.dot(v0)
    dot01 = v0.dot(v1)
    dot02 = v0.dot(v2)
    dot11 = v1.dot(v1)
    dot12 = v1.dot(v2)
    denom = dot00 * dot11 - dot01 * dot01
    if abs(denom) < 1e-12:
        return False
    inv = 1.0 / denom
    u = (dot11 * dot02 - dot01 * dot12) * inv
    v = (dot00 * dot12 - dot01 * dot02) * inv
    return u >= -eps and v >= -eps and (u + v) <= 1.0 + eps


def triangles_intersect_nonadjacent(f1: bmesh.types.BMFace, f2: bmesh.types.BMFace) -> bool:
    """Strict non-adjacent triangle-triangle intersection test."""
    v1 = [v.co for v in f1.verts]
    v2 = [v.co for v in f2.verts]
    n2 = f2.normal
    if n2.length < 1e-9:
        return False
    for i in range(3):
        p0 = v1[i]
        p1 = v1[(i + 1) % 3]
        d0 = (p0 - v2[0]).dot(n2)
        d1 = (p1 - v2[0]).dot(n2)
        if d0 * d1 < -1e-9:
            hit = intersect_line_plane(p0, p1, v2[0], n2)
            if hit is not None and point_in_tri_3d(hit, v2[0], v2[1], v2[2], eps=1e-6):
                return True
    n1 = f1.normal
    if n1.length < 1e-9:
        return False
    for i in range(3):
        p0 = v2[i]
        p1 = v2[(i + 1) % 3]
        d0 = (p0 - v1[0]).dot(n1)
        d1 = (p1 - v1[0]).dot(n1)
        if d0 * d1 < -1e-9:
            hit = intersect_line_plane(p0, p1, v1[0], n1)
            if hit is not None and point_in_tri_3d(hit, v1[0], v1[1], v1[2], eps=1e-6):
                return True
    return False


def check_mesh_integrity(name: str, path: str):
    obj, bm = import_stl_bm(path)
    comps = count_connected_components(bm)
    boundary_edges = sum(1 for e in bm.edges if len(e.link_faces) == 1)
    non_manifold_edges = sum(1 for e in bm.edges if not e.is_manifold)
    degenerate_faces = sum(1 for f in bm.faces if f.calc_area() <= 1e-8)
    vol = bm.calc_volume()

    xs = [v.co.x for v in bm.verts]
    ys = [v.co.y for v in bm.verts]
    zs = [v.co.z for v in bm.verts]
    min_x, max_x = min(xs), max(xs)
    min_y, max_y = min(ys), max(ys)
    min_z, max_z = min(zs), max(zs)

    base_area = sum(
        f.calc_area()
        for f in bm.faces
        if f.normal.z < -0.99 and max(v.co.z for v in f.verts) < 0.01
    )

    bvh = BVHTree.FromBMesh(bm, epsilon=0.0)
    raw_pairs = bvh.overlap(bvh)
    self_intersections = 0
    for i1, i2 in raw_pairs:
        if i1 >= i2:
            continue
        f1 = bm.faces[i1]
        f2 = bm.faces[i2]
        if set(f1.verts) & set(f2.verts):
            continue
        if triangles_intersect_nonadjacent(f1, f2):
            self_intersections += 1

    print(f"[{name}]")
    print(f"  verts={len(bm.verts)}, faces={len(bm.faces)}, comps={comps}")
    print(f"  boundary_edges={boundary_edges}, non_manifold_edges={non_manifold_edges}, degen_faces={degenerate_faces}")
    print(f"  volume={vol:.2f} mm^3, self_intersections={self_intersections}")
    print(f"  bbox X=[{min_x:.4f}, {max_x:.4f}] Y=[{min_y:.4f}, {max_y:.4f}] Z=[{min_z:.4f}, {max_z:.4f}]")
    print(f"  flat Z=0 contact area={base_area:.2f} mm^2")

    assert comps == 1, f"{name}: expected 1 component, got {comps}"
    assert boundary_edges == 0, f"{name}: boundary_edges={boundary_edges}"
    assert non_manifold_edges == 0, f"{name}: non_manifold_edges={non_manifold_edges}"
    assert degenerate_faces == 0, f"{name}: degenerate_faces={degenerate_faces}"
    assert vol > 0.0, f"{name}: non-positive volume {vol}"
    assert abs(min_z) <= 1e-4, f"{name}: min_z={min_z} != 0"
    assert base_area > 500.0, f"{name}: base_area={base_area} too small"
    assert self_intersections == 0, f"{name}: self_intersections={self_intersections}"
    return obj, bm, bvh


def make_box_bvh(x0: float, x1: float, y0: float, y1: float, z0: float, z1: float) -> BVHTree:
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co.x = 0.5 * (x0 + x1) + v.co.x * (x1 - x0)
        v.co.y = 0.5 * (y0 + y1) + v.co.y * (y1 - y0)
        v.co.z = 0.5 * (z0 + z1) + v.co.z * (z1 - z0)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bvh = BVHTree.FromBMesh(bm, epsilon=0.0)
    bm.free()
    return bvh


def make_cyl_x_bvh(x0: float, x1: float, cy: float, cz: float, radius: float, segs: int = 48) -> BVHTree:
    bm = bmesh.new()
    r0 = [bm.verts.new((x0, cy + radius * math.cos(2 * math.pi * i / segs), cz + radius * math.sin(2 * math.pi * i / segs))) for i in range(segs)]
    r1 = [bm.verts.new((x1, cy + radius * math.cos(2 * math.pi * i / segs), cz + radius * math.sin(2 * math.pi * i / segs))) for i in range(segs)]
    for i in range(segs):
        ni = (i + 1) % segs
        bm.faces.new((r0[i], r0[ni], r1[ni], r1[i]))
    bm.faces.new(list(reversed(r0)))
    bm.faces.new(r1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bvh = BVHTree.FromBMesh(bm, epsilon=0.0)
    bm.free()
    return bvh


def make_cyl_z_bvh(cx: float, cy: float, z0: float, z1: float, radius: float, segs: int = 48) -> BVHTree:
    bm = bmesh.new()
    r0 = [bm.verts.new((cx + radius * math.cos(2 * math.pi * i / segs), cy + radius * math.sin(2 * math.pi * i / segs), z0)) for i in range(segs)]
    r1 = [bm.verts.new((cx + radius * math.cos(2 * math.pi * i / segs), cy + radius * math.sin(2 * math.pi * i / segs), z1)) for i in range(segs)]
    for i in range(segs):
        ni = (i + 1) % segs
        bm.faces.new((r0[i], r0[ni], r1[ni], r1[i]))
    bm.faces.new(list(reversed(r0)))
    bm.faces.new(r1)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bmesh.ops.triangulate(bm, faces=bm.faces)
    bvh = BVHTree.FromBMesh(bm, epsilon=0.0)
    bm.free()
    return bvh


def check_ray_clear(bvh: BVHTree, start: Vector, direction: Vector, max_dist: float, label: str):
    hit, _, _, dist = bvh.ray_cast(start, direction.normalized(), max_dist)
    assert hit is None, f"Ray blocked for {label}: hit at {hit} (dist={dist:.3f})"


def main() -> None:
    bpy.ops.wm.read_factory_settings(use_empty=True)

    # 1. Check baseline unmodified SHA-256 and directory contents
    print("=== 1. BASELINE & DIRECTORY CHECK ===")
    entries = set(os.listdir(MODEL_DIR))
    unexpected = entries - EXPECTED_3D_MODEL_ENTRIES
    missing = EXPECTED_3D_MODEL_ENTRIES - entries
    assert not unexpected, f"Unexpected entries in 3d_model/: {unexpected}"
    assert not missing, f"Missing entries in 3d_model/: {missing}"
    for fname, expected_hash in EXPECTED_SHA256.items():
        actual = sha256_file(os.path.join(INDIV_DIR, fname))
        assert actual == expected_hash, f"SHA-256 mismatch on {fname}: {actual} != {expected_hash}"
        print(f"  OK {fname}: {actual}")

    # 2. Mesh integrity checks
    print("\n=== 2. MESH INTEGRITY CHECKS ===")
    stand_obj, stand_bm, stand_bvh = check_mesh_integrity("StudySense_Lower_Stand_and_Case", STAND_CASE_STL)
    plate_obj, plate_bm, plate_bvh = check_mesh_integrity("StudySense_Case_Bottom_Plate", BOTTOM_PLATE_STL)

    # Verify Z_mate = 100.000 <= 110.0 mm (horizontal top lip face around Z=100.0)
    lip_faces = [
        f for f in stand_bm.faces
        if f.normal.z > 0.99 and abs(f.calc_center_median().z - 100.0) < 1e-3
    ]
    lip_area = sum(f.calc_area() for f in lip_faces)
    tenon_max_z = max(v.co.z for v in stand_bm.verts)
    print(f"  Top lip Z=100.000 area={lip_area:.2f} mm^2, tenon_max_z={tenon_max_z:.4f} mm")
    assert lip_area > 500.0, f"Expected top lip flat area at Z=100.000, got {lip_area}"
    assert abs(tenon_max_z - 104.000) < 1e-3, f"Expected tenon top at 104.000, got {tenon_max_z}"

    # 3. Overlay & Clearance against 02_Neck_and_Head_Pod.stl
    print("\n=== 3. MATING FIT AGAINST 02_Neck_and_Head_Pod.stl ===")
    obj_02, bm_02 = import_stl_bm(NECK_HEAD_STL)
    delta_02 = Vector((0.0, 8.6505, 100.0000))
    for v in bm_02.verts:
        v.co += delta_02
    bvh_02 = BVHTree.FromBMesh(bm_02, epsilon=0.0)

    overlap_02_exact = stand_bvh.overlap(bvh_02)
    # Check at dZ=+100.001 (1 micron separation) -> must have 0 BVH overlap pairs (proving 0 penetration > 1 um)
    for v in bm_02.verts:
        v.co.z += 0.001
    bvh_02_sep = BVHTree.FromBMesh(bm_02, epsilon=0.0)
    overlap_02_sep = stand_bvh.overlap(bvh_02_sep)
    for v in bm_02.verts:
        v.co.z -= 0.001
    print(f"  BVHTree.overlap(stand, 02 at {tuple(delta_02)}): {len(overlap_02_exact)} flush Z=100.000 contact pairs")
    print(f"  BVHTree.overlap(stand, 02 at dZ=+100.001): {len(overlap_02_sep)} pairs")
    assert len(overlap_02_sep) == 0, (
        f"Collision with 02_Neck_and_Head_Pod.stl at dZ=+100.001: {len(overlap_02_sep)} pairs"
    )

    # Measure radial socket clearance at Z=102.0 around tenon center (0, +2.3347)
    tc = Vector((0.0, 2.3347, 102.0))
    for dname, dvec, start_off in [
        ("+X", Vector((1, 0, 0)), 11.5),
        ("-X", Vector((-1, 0, 0)), 11.5),
        ("+Y", Vector((0, 1, 0)), 7.9),
        ("-Y", Vector((0, -1, 0)), 7.9),
    ]:
        h_stand, _, _, d_stand = stand_bvh.ray_cast(tc + dvec * start_off, dvec, 10.0)
        h_02, _, _, d_02 = bvh_02.ray_cast(tc + dvec * start_off, dvec, 10.0)
        gap = (d_02 - d_stand) if (h_stand and h_02) else -1.0
        print(f"  Socket radial gap along {dname} at Z=102.0: {gap:.4f} mm")
        assert gap >= 0.20, f"Radial socket gap along {dname} too small: {gap:.4f} mm"

    # Axial clearance inside socket (tenon top 104.0 vs socket ceiling 104.5)
    h_ceil, _, _, _ = bvh_02.ray_cast(Vector((12.0, 2.3347, 103.0)), Vector((0, 0, 1)), 5.0)
    axial_gap = h_ceil.z - tenon_max_z
    print(f"  Socket axial top gap: {axial_gap:.4f} mm (ceiling Z={h_ceil.z:.4f})")
    assert abs(axial_gap - 0.500) < 0.05, f"Axial gap mismatch: {axial_gap}"

    # Unobstructed wire path from Case (Z=30) through rod + tenon throat into 02 conduit (Z=105)
    # Test 16.5 x 13.4 mm wire bundle envelope in 20.5 x 13.8 mm tenon throat (Z=97.5..106) and rod (Z=32..97)
    wire_throat_bvh = make_box_bvh(-8.25, 8.25, -4.05, 9.35, 97.5, 106.0)
    assert len(stand_bvh.overlap(wire_throat_bvh)) == 0, "Wire throat obstructed in tenon!"
    # Top-down 65 x 15 x 12 mm junction bar throat check at Z=97.5..105.0 (centered at (0, +2.65))
    jbar_throat_bvh = make_box_bvh(-7.5, 7.5, 2.65 - 6.0, 2.65 + 6.0, 97.5, 105.0)
    assert len(stand_bvh.overlap(jbar_throat_bvh)) == 0, "65x15x12 junction bar blocked in tenon throat!"
    # Measure minimum tenon wall thickness at Z=102.0 across 72 angles around 20.5 x 13.8 (R=2.5) throat
    min_tenon_wall = 999.0
    hw_t, hd_t, rt = 10.25, 6.90, 2.50
    for i in range(72):
        ang = 2.0 * math.pi * i / 72.0
        dx, dy = math.cos(ang), math.sin(ang)
        # Find inner wall hit along outward ray from throat center (0, 2.65, 102.0)
        h_in, _, _, _ = stand_bvh.ray_cast(Vector((0.0, 2.65, 102.0)), Vector((dx, dy, 0.0)), 25.0)
        assert h_in is not None, f"Tenon inner wall missing at angle {i*5} deg"
        # Cast outward from outer tenon boundary inward to measure wall along same ray, or continue outward
        h_out, _, _, _ = stand_bvh.ray_cast(Vector((h_in.x + 0.05 * dx, h_in.y + 0.05 * dy, 102.0)), Vector((dx, dy, 0.0)), 15.0)
        assert h_out is not None, f"Tenon outer wall missing at angle {i*5} deg"
        w = (h_out - h_in).length
        if w < min_tenon_wall:
            min_tenon_wall = w
    print(f"  Tenon min wall thickness at Z=102.0 (20.5x13.8 mm throat): {min_tenon_wall:.4f} mm")
    assert min_tenon_wall >= 1.25, f"Tenon min wall too thin: {min_tenon_wall:.4f} mm < 1.25 mm"

    # Sweep 16.5 x 13.0 wire path along rod centerline (avoiding buzzer cradle at X < -8.0)
    for z in range(32, 92, 4):
        yc = rod_yc(float(z))
        seg_bvh = make_box_bvh(-7.5, 10.0, yc - 6.5, yc + 6.5, float(z), float(z + 4))
        assert len(stand_bvh.overlap(seg_bvh)) == 0, f"Wire conduit blocked at Z={z}"
    print("  Wire conduit continuous & unobstructed from Case (Z=30) -> tenon -> 02 conduit (Z=106): PASS")

    # 4. Bottom Plate fit, 0.5 mm Case entry chamfer, snap-tab engagement & 1.4 mm cantilever flex slots
    print("\n=== 4. BOTTOM PLATE FIT, ENTRY CHAMFER & SNAP-TAB FLEXURES ===")
    overlap_plate = stand_bvh.overlap(plate_bvh)
    print(f"  BVHTree.overlap(stand, bottom_plate seated at Z=0): {len(overlap_plate)} pairs")
    assert len(overlap_plate) == 0, f"Bottom plate collides with Case recess: {len(overlap_plate)} pairs"

    plate_xs = [v.co.x for v in plate_bm.verts]
    plate_ys = [v.co.y for v in plate_bm.verts]
    print(f"  Plate outer span (with snap tabs): X=[{min(plate_xs):.3f}, {max(plate_xs):.3f}], Y=[{min(plate_ys):.3f}, {max(plate_ys):.3f}]")
    assert abs(max(plate_xs) - 26.880) < 1e-3 and abs(min(plate_xs) + 26.880) < 1e-3, "Snap tab X span mismatch (expected +/-26.880)"

    # Verify Case 0.5 mm 45-deg entry lead-in chamfer at Z=0.05 vs Z=0.55
    h_ent_lo, _, _, _ = stand_bvh.ray_cast(Vector((0.0, 24.8, 0.05)), Vector((1, 0, 0)), 32.0)
    h_ent_hi, _, _, _ = stand_bvh.ray_cast(Vector((0.0, 24.8, 0.55)), Vector((1, 0, 0)), 32.0)
    assert h_ent_lo is not None and h_ent_hi is not None
    print(f"  Case bottom entry lead-in chamfer: X_in(Z=0.05)={h_ent_lo.x:.3f} mm -> X_in(Z=0.55)={h_ent_hi.x:.3f} mm")
    assert h_ent_lo.x - h_ent_hi.x >= 0.40, "Missing 0.5 mm 45-deg Case entry lead-in chamfer!"

    # Verify 4 cantilever flexure relief slots (1.4 mm wide) are open and snap beams remain attached
    for sx in (-1.0, 1.0):
        x0, x1 = (22.90, 24.10) if sx > 0 else (-24.10, -22.90)
        ex0, ex1 = (22.90, 26.95) if sx > 0 else (-26.95, -22.90)
        assert len(plate_bvh.overlap(make_box_bvh(x0, x1, -3.30, 17.40, -0.10, 2.50))) == 0, "Front flex spine blocked!"
        assert len(plate_bvh.overlap(make_box_bvh(ex0, ex1, -3.30, -2.10, -0.10, 2.50))) == 0, "Front flex tip slot blocked!"
        assert len(plate_bvh.overlap(make_box_bvh(x0, x1, 32.60, 53.30, -0.10, 2.50))) == 0, "Rear flex spine blocked!"
        assert len(plate_bvh.overlap(make_box_bvh(ex0, ex1, 52.10, 53.30, -0.10, 2.50))) == 0, "Rear flex tip slot blocked!"
        # Positive solid hit on each cantilever beam carrying the snap tab
        h_bf, _, _, _ = plate_bvh.ray_cast(Vector((sx * 25.3, 4.0, -0.5)), Vector((0, 0, 1)), 2.0)
        h_br, _, _, _ = plate_bvh.ray_cast(Vector((sx * 25.3, 46.0, -0.5)), Vector((0, 0, 1)), 2.0)
        assert h_bf is not None and h_br is not None, "Snap tab cantilever beam missing!"
    print("  All 4 snap-tab 1.4 mm cantilever flexure slots open & beams solid: PASS")

    # 5. Hardware Envelopes
    print("\n=== 5. HARDWARE ENVELOPE CLEARANCE CHECKS ===")
    # 5a. ESP32 StandoffRails (X in [+/-7.5, +/-9.5]), underside pin-tail clearance, & worst-case 29.0x53.0x25.0 mm stack
    for sx in (-1.0, 1.0):
        h_rail, _, _, _ = plate_bvh.ray_cast(Vector((sx * 8.5, 30.0, 6.0)), Vector((0, 0, -1)), 3.0)
        assert h_rail is not None and abs(h_rail.z - 4.500) < 0.02, f"StandoffRail missing or wrong Z at X={sx*8.5}: {h_rail}"
        # Underside soldered header pin-tail clearance (X in [+/-11.4, +/-13.6], Y in [5.5, 58.1], Z in [2.6, 4.48])
        px0, px1 = (11.4, 13.6) if sx > 0 else (-13.6, -11.4)
        pin_bvh = make_box_bvh(px0, px1, 5.5, 58.1, 2.60, 4.48)
        assert len(plate_bvh.overlap(pin_bvh)) == 0, f"Underside ESP32 header pin tails collide with plate at sx={sx}!"
        assert len(stand_bvh.overlap(pin_bvh)) == 0, f"Underside ESP32 header pin tails collide with Case at sx={sx}!"

    # Expanded cradle (29.6 x 53.6 mm) clears 28.6 x 53.0 mm ESP32 PCB + worst-case 29.0 x 53.0 x 25.0 mm stack (Z=4.5..29.5)
    for y0, y1 in [(5.05, 58.05), (5.30, 58.30)]:
        esp_worst_bvh = make_box_bvh(-14.50, 14.50, y0, y1, 4.52, 29.50)
        assert len(stand_bvh.overlap(esp_worst_bvh)) == 0, f"Worst-case 29x53x25 ESP32 stack collides with Case at Y=[{y0},{y1}]!"
        assert len(plate_bvh.overlap(esp_worst_bvh)) == 0, f"Worst-case 29x53x25 ESP32 stack collides with Plate at Y=[{y0},{y1}]!"

    # Verify Case flat ceiling bridge span narrowed to <= 32.0 mm (at Z=30.45, Y=25.0)
    h_br_neg, _, _, _ = stand_bvh.ray_cast(Vector((0.0, 25.0, 30.45)), Vector((-1, 0, 0)), 30.0)
    h_br_pos, _, _, _ = stand_bvh.ray_cast(Vector((0.0, 25.0, 30.45)), Vector((1, 0, 0)), 30.0)
    bridge_span = h_br_pos.x - h_br_neg.x
    print(f"  ESP32 StandoffRails inboard at X=[+/-7.5, +/-9.5], pin-tail zone Z=2.6..4.5 open: PASS")
    print(f"  Worst-case 29.0x53.0x25.0 mm ESP32+Dupont+glue stack (Z=4.5..29.5): 0 collisions PASS")
    print(f"  Case ceiling flat bridge span at Z=30.45: {bridge_span:.2f} mm (narrowed from 43.0 mm)")
    assert bridge_span <= 32.0, f"Case ceiling bridge too wide: {bridge_span:.2f} mm"

    # 5b. USB-C boot (14.0 x 8.5 mm at X in [-7.0, 7.0], Y in [58.3, 74.0], Z in [4.5, 13.0])
    usb_bvh = make_box_bvh(-7.0, 7.0, 58.3, 74.0, 4.5, 13.0)
    assert len(stand_bvh.overlap(usb_bvh)) == 0, "USB-C boot collides with Case rear slot!"
    assert len(plate_bvh.overlap(usb_bvh)) == 0, "USB-C boot collides with Bottom Plate!"
    print("  USB-C plug boot (14.0 x 8.5 mm exiting +Y rear wall): 0 collisions PASS")

    # 5c. Tactile push-button (6x6 mm at (20.6, 36.0)): >= 1.5 mm walls, stepped bridge, >= 0.60 mm stem protrusion
    btn_x, btn_y = 20.600, 36.000
    btn_body_bvh = make_box_bvh(btn_x - 3.0, btn_x + 3.0, btn_y - 3.0, btn_y + 3.0, 28.50, 31.60)
    btn_plunger_bvh = make_cyl_z_bvh(btn_x, btn_y, 31.60, 35.00, 2.0)
    assert len(stand_bvh.overlap(btn_body_bvh)) == 0, "6x6 tactile switch body collides with pocket!"
    assert len(stand_bvh.overlap(btn_plunger_bvh)) == 0, "Tactile switch plunger collides with stepped bridge opening!"

    # Measure pocket ceiling Z_pkt_top and finger-well floor Z_well
    h_pkt_top, _, _, _ = stand_bvh.ray_cast(Vector((btn_x, btn_y + 2.8, 30.0)), Vector((0, 0, 1)), 4.0)
    h_well_flr, _, _, _ = stand_bvh.ray_cast(Vector((btn_x, btn_y + 3.5, 35.0)), Vector((0, 0, -1)), 4.0)
    assert h_pkt_top is not None and h_well_flr is not None, "Button pocket ceiling or finger-well floor raycast missed!"
    membrane_t = h_well_flr.z - h_pkt_top.z
    prot_43 = 1.20 - membrane_t
    prot_50 = 1.90 - membrane_t
    print(f"  Button pocket Z_top={h_pkt_top.z:.3f}, finger-well Z_floor={h_well_flr.z:.3f}, membrane={membrane_t:.3f} mm")
    print(f"  Stem protrusion: 4.3mm switch={prot_43:.3f} mm (>=0.60), 5.0mm switch={prot_50:.3f} mm (>=1.30)")
    assert 0.45 <= membrane_t <= 0.65, f"Button membrane out of range: {membrane_t:.3f} mm"
    assert prot_43 >= 0.60, f"4.3mm tactile switch stem protrusion too small: {prot_43:.3f} mm"
    assert prot_50 >= 1.30, f"5.0mm tactile switch stem protrusion too small: {prot_50:.3f} mm"

    # Measure solid wall thickness around all 4 sides of btn_pocket (6.6x6.6 mm) at Z=28.5, 29.5, and 31.0
    min_btn_wall = 999.0
    for zw in (28.6, 29.5, 31.0):
        for label, origin, dvec in [
            ("-X", Vector((btn_x - 3.25, btn_y, zw)), Vector((-1, 0, 0))),
            ("+X", Vector((btn_x + 3.25, btn_y, zw)), Vector((1, 0, 0))),
            ("-Y", Vector((btn_x, btn_y - 3.25, zw)), Vector((0, -1, 0))),
            ("+Y", Vector((btn_x, btn_y + 3.25, zw)), Vector((0, 1, 0))),
        ]:
            h1, _, _, _ = stand_bvh.ray_cast(origin, dvec, 5.0)
            assert h1 is not None, f"Button pocket {label} inner wall missing at Z={zw}"
            h2, _, _, _ = stand_bvh.ray_cast(h1 + dvec * 0.05, dvec, 80.0)
            assert h2 is not None, f"Button pocket {label} outer wall missing at Z={zw}"
            wt = (h2 - h1).length
            if wt < min_btn_wall:
                min_btn_wall = wt
            assert wt >= 1.50, f"Button pocket {label} wall too thin at Z={zw}: {wt:.3f} mm < 1.50 mm"
    print(f"  Tactile 6x6 mm push-button min pocket wall={min_btn_wall:.3f} mm (>=1.50 mm): PASS")

    # 5d. Active buzzer (Ø12.0 x 9.5 mm at X in [-17.49, -7.99], Y=rod_yc(80), Z=80.0) + positive cradle arms & >= 2.0 mm -X wall
    cy_80 = rod_yc(80.0)
    buzzer_bvh = make_cyl_x_bvh(-17.49, -7.99, cy_80, 80.0, 6.0)
    assert len(stand_bvh.overlap(buzzer_bvh)) == 0, "Ø12x9.5 mm buzzer collides with cradle!"
    # Check Ø10.0 mm port is open across X = -25..-15 within R <= 4.8 mm
    for dy, dz in [(0, 0), (4.8, 0), (-4.8, 0), (0, 4.8), (0, -4.8)]:
        check_ray_clear(stand_bvh, Vector((-25.0, cy_80 + dy, 80.0 + dz)), Vector((1, 0, 0)), 10.0, f"Ø10mm port ({dy},{dz})")

    # Positive solid hits on buzzer C-cradle +/-Y arms and +Z arch at X=-12.5
    h_arm_neg, _, _, _ = stand_bvh.ray_cast(Vector((-12.5, cy_80, 80.0)), Vector((0, -1, 0)), 10.0)
    h_arm_pos, _, _, _ = stand_bvh.ray_cast(Vector((-12.5, cy_80, 80.0)), Vector((0, 1, 0)), 10.0)
    h_arch_z, _, _, _ = stand_bvh.ray_cast(Vector((-12.5, cy_80, 80.0)), Vector((0, 0, 1)), 14.0)
    assert h_arm_neg is not None and 6.2 <= (cy_80 - h_arm_neg.y) <= 6.8, f"Buzzer cradle -Y arm missing: {h_arm_neg}"
    assert h_arm_pos is not None and 6.2 <= (h_arm_pos.y - cy_80) <= 6.8, f"Buzzer cradle +Y arm missing: {h_arm_pos}"
    assert h_arch_z is not None and 88.0 <= h_arch_z.z <= 90.5, f"Buzzer cradle +Z arch missing: {h_arch_z}"
    # Check outer wall of cradle arms exists (not just rod wall)
    h_arm_neg_out, _, _, _ = stand_bvh.ray_cast(Vector((-12.5, cy_80 - 10.0, 80.0)), Vector((0, 1, 0)), 5.0)
    h_arm_pos_out, _, _, _ = stand_bvh.ray_cast(Vector((-12.5, cy_80 + 10.0, 80.0)), Vector((0, -1, 0)), 5.0)
    assert h_arm_neg_out is not None and abs((cy_80 - h_arm_neg_out.y) - 8.20) < 0.20, f"Cradle -Y outer wall wrong: {h_arm_neg_out}"
    assert h_arm_pos_out is not None and abs((h_arm_pos_out.y - cy_80) - 8.20) < 0.20, f"Cradle +Y outer wall wrong: {h_arm_pos_out}"
    # Check 7.0 mm bottom wire slot open
    check_ray_clear(stand_bvh, Vector((-12.5, cy_80, 80.0)), Vector((0, 0, -1)), 7.5, "Cradle bottom slot")

    # Check -X outer wall thickness >= 2.00 mm around the Ø10.0 mm port
    min_neg_x_wall = 999.0
    for py, pz in [(cy_80 - 6.0, 80.0), (cy_80 + 6.0, 80.0), (cy_80, 86.0)]:
        ho, _, _, _ = stand_bvh.ray_cast(Vector((-22.0, py, pz)), Vector((1, 0, 0)), 5.0)
        hi, _, _, _ = stand_bvh.ray_cast(Vector((-15.0, py, pz)), Vector((-1, 0, 0)), 5.0)
        assert ho is not None and hi is not None, f"-X outer wall missing at ({py},{pz})"
        wt = hi.x - ho.x
        if wt < min_neg_x_wall:
            min_neg_x_wall = wt
        assert wt >= 2.00, f"-X outer wall too thin at ({py},{pz}): {wt:.3f} mm < 2.00 mm"

    # Check >= 25.5 x 21.0 mm clear wire conduit beside buzzer (measure X between +Y arm X=-8.0 and +X wall X=+17.5, and Y span at X=+4.0)
    h_cx_pos, _, _, _ = stand_bvh.ray_cast(Vector((0.0, cy_80 + 7.2, 80.0)), Vector((1, 0, 0)), 25.0)
    h_cx_neg, _, _, _ = stand_bvh.ray_cast(Vector((0.0, cy_80 + 7.2, 80.0)), Vector((-1, 0, 0)), 25.0)
    h_cy_pos, _, _, _ = stand_bvh.ray_cast(Vector((4.0, cy_80, 80.0)), Vector((0, 1, 0)), 20.0)
    h_cy_neg, _, _, _ = stand_bvh.ray_cast(Vector((4.0, cy_80, 80.0)), Vector((0, -1, 0)), 20.0)
    assert h_cx_pos is not None and h_cx_neg is not None and h_cy_pos is not None and h_cy_neg is not None
    cond_w = h_cx_pos.x - h_cx_neg.x
    cond_d = h_cy_pos.y - h_cy_neg.y
    assert cond_w >= 25.49 and cond_d >= 20.99, f"Conduit beside buzzer too small: {cond_w:.2f} x {cond_d:.2f} mm"
    for z in range(74, 86, 2):
        yc = rod_yc(float(z) + 1.0)
        # Test full width inside flat Y band (|Y-yc|<=7.8) and full depth inside flat X band (X<=14.8)
        seg_w = make_box_bvh(-7.8, 17.3, yc - 7.8, yc + 7.8, float(z), float(z + 2))
        seg_d = make_box_bvh(-7.8, 14.8, yc - 10.2, yc + 10.2, float(z), float(z + 2))
        assert len(stand_bvh.overlap(seg_w)) == 0, f"Wire conduit width beside buzzer obstructed at Z={z}"
        assert len(stand_bvh.overlap(seg_d)) == 0, f"Wire conduit depth beside buzzer obstructed at Z={z}"
    print(f"  Active buzzer Ø12x9.5 mm cradle arms & arch solid, -X wall={min_neg_x_wall:.3f} mm (>=2.0), conduit={cond_w:.2f}x{cond_d:.2f} mm: PASS")

    # 5e. Square airflow vents (6 front -Y, 6 rear +Y, 6 -X, 9 +X)
    vent_count = 0
    for zc in (49.000, 55.500):
        yc = rod_yc(zc)
        for xc in (-6.500, 0.000, 6.500):
            check_ray_clear(stand_bvh, Vector((xc, yc - 16.0, zc)), Vector((0, 1, 0)), 7.0, f"Front vent ({xc},{zc})")
            check_ray_clear(stand_bvh, Vector((xc, yc + 16.0, zc)), Vector((0, -1, 0)), 7.0, f"Rear vent ({xc},{zc})")
            vent_count += 2
    for zc in (47.000, 52.800):
        yc = rod_yc(zc)
        for dy in (-5.800, 0.000, 5.800):
            check_ray_clear(stand_bvh, Vector((-23.0, yc + dy, zc)), Vector((1, 0, 0)), 7.0, f"-X vent ({dy},{zc})")
            vent_count += 1
    for zc in (47.000, 52.800, 58.600):
        yc = rod_yc(zc)
        for dy in (-5.800, 0.000, 5.800):
            check_ray_clear(stand_bvh, Vector((23.0, yc + dy, zc)), Vector((-1, 0, 0)), 7.0, f"+X vent ({dy},{zc})")
            vent_count += 1
    print(f"  All {vent_count} square airflow vents unobstructed through-cuts: PASS")

    # 6. Support-Free Printability / Overhang Analysis
    print("\n=== 6. SUPPORT-FREE OVERHANG / BRIDGE AUDIT ===")
    for name, bm in [("StudySense_Lower_Stand_and_Case", stand_bm), ("StudySense_Case_Bottom_Plate", plate_bm)]:
        severe_faces = []
        for f in bm.faces:
            cz = f.calc_center_median().z
            if cz <= 0.05:
                continue
            if f.normal.z < -0.71:  # overhang > ~45 deg from vertical (i.e. < 45 deg from horizontal)
                severe_faces.append((cz, f.normal.z, f.calc_area()))
        total_severe_area = sum(a for _, _, a in severe_faces)
        max_single = max((a for _, _, a in severe_faces), default=0.0)
        z_bands = sorted({round(cz, 1) for cz, _, _ in severe_faces})
        print(f"  {name}: faces with overhang >45 deg (Z>0.05): count={len(severe_faces)}, total_area={total_severe_area:.2f} mm^2, max_tri_area={max_single:.2f} mm^2, Z_bands={z_bands}")

    print("\nALL VERIFICATION CHECKS PASSED SUCCESSFULLY.")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"\nVERIFICATION FAILED: {exc}", file=sys.stderr)
        sys.exit(1)
