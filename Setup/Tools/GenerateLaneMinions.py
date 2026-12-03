"""Blender --background --python Setup/Tools/GenerateLaneMinions.py
Build two original low-poly minions, source .blend, engine-coordinate OBJ and a preview.
Uses a separate Blender process so the user's open scene is untouched.
"""
import bpy
import json
import math
from pathlib import Path
from mathutils import Vector

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "MyProject/Content/FBX/LaneMinions"
OUT.mkdir(parents=True, exist_ok=True)
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)

MATERIALS = {}
for name, color in {"Cloth":(.62,.65,.70,1), "Metal":(.70,.73,.78,1),
                    "Dark":(.13,.16,.20,1), "Face":(.92,.83,.62,1), "Gem":(.70,.94,1,1)}.items():
    mat = bpy.data.materials.new(name)
    mat.diffuse_color = color
    mat.use_nodes = True
    bsdf = mat.node_tree.nodes.get("Principled BSDF")
    bsdf.inputs["Base Color"].default_value = color
    bsdf.inputs["Metallic"].default_value = .55 if name == "Metal" else .05
    bsdf.inputs["Roughness"].default_value = .5
    MATERIALS[name] = mat

def finish(name, mat):
    obj = bpy.context.object
    obj.name = name
    obj.data.materials.append(MATERIALS[mat])
    return obj

def box(name, pos, size, mat="Metal"):
    bpy.ops.mesh.primitive_cube_add(size=1, location=pos)
    obj = finish(name, mat)
    obj.scale = size
    return obj

def cone(name, pos, r1, r2, height, mat="Cloth", vertices=8):
    bpy.ops.mesh.primitive_cone_add(vertices=vertices, radius1=r1, radius2=r2, depth=height, location=pos)
    return finish(name, mat)

def orb(name, pos, radius, mat="Face", scale=(1,1,1)):
    bpy.ops.mesh.primitive_ico_sphere_add(subdivisions=1, radius=radius, location=pos)
    obj = finish(name, mat)
    obj.scale = scale
    return obj

GROUPS = {}
for kind in ("Melee", "Ranged"):
    before = set(bpy.data.objects)
    if kind == "Melee":
        box("LeftBoot", (8,28,19), (64,35,38), "Dark")
        box("RightBoot", (8,-28,19), (64,35,38), "Dark")
        cone("Tunic", (0,0,86), 57,43,100)
        box("Breastplate", (34,0,119), (18,78,70))
        orb("LeftPauldron", (0,57,136), 27, "Metal")
        orb("RightPauldron", (0,-57,136), 27, "Metal")
        orb("Face", (10,0,182), 36, "Face")
        cone("Helmet", (0,0,203), 41,26,41, "Metal")
        box("Visor", (40,0,188), (4,47,10), "Dark")
        box("Shield", (39,80,112), (20,66,102), "Metal")
        box("ShieldCrest", (51,80,112), (7,17,73), "Cloth")
        box("SwordHilt", (18,-72,102), (15,15,45), "Dark")
        box("SwordGuard", (18,-72,130), (20,51,12), "Metal")
        blade = cone("SwordBlade", (18,-72,189), 15,0,112, "Metal",4)
        blade.rotation_euler.z = math.pi/4
        box("HelmetPlume", (-7,0,234), (39,11,25), "Cloth")
    else:
        cone("Robe", (0,0,70), 67,34,130)
        cone("Collar", (0,0,145), 45,34,30, "Metal")
        orb("Hood", (-8,0,188), 48, "Cloth")
        orb("Face", (29,0,183), 27, "Face", (.4,1,1))
        box("EyeBand", (41,0,187), (3,35,8), "Dark")
        cone("PointedHat", (-10,0,231), 40,0,70)
        orb("StaffHand", (26,-54,126), 18, "Metal")
        cone("Staff", (30,-75,126), 7,7,240, "Dark")
        cone("StaffCrown", (30,-75,241), 20,13,30, "Metal")
        orb("StaffCrystal", (30,-75,272), 27, "Gem", (.8,.8,1.5))
        box("Belt", (0,0,110), (72,78,12), "Metal")
    GROUPS[kind] = [o for o in bpy.data.objects if o not in before and o.type == "MESH"]

def export(kind, objects):
    lines = ["# Original Blender minion; OBJ->engine (-Z,X,Y).", f"mtllib {kind}.mtl", f"o {kind}"]
    positions, triangles, normal_index = [], [], 0
    for obj in objects:
        mesh = obj.data
        mesh.calc_loop_triangles()
        offset = len(positions)
        positions.extend(obj.matrix_world @ v.co for v in mesh.vertices)
        normal_matrix = obj.matrix_world.to_3x3().inverted().transposed()
        for tri in mesh.loop_triangles:
            n = (normal_matrix @ tri.normal).normalized()
            triangles.append(([offset+i+1 for i in tri.vertices], n, obj.data.materials[0].name))
    for v in positions:
        lines.append(f"v {v.y:.6f} {v.z:.6f} {-v.x:.6f}")
    for _, n, _ in triangles:
        lines.append(f"vn {n.y:.6f} {n.z:.6f} {-n.x:.6f}")
    material = None
    for i, (indices, _, mat) in enumerate(triangles, 1):
        if material != mat:
            lines.append("usemtl " + mat)
            material = mat
        lines.append("f " + " ".join(f"{v}//{i}" for v in reversed(indices)))
    (OUT / (kind+".obj")).write_text("\n".join(lines)+"\n", encoding="utf-8")
    mtl=[]
    matdir=OUT/"Materials"
    matdir.mkdir(exist_ok=True)
    for name, mat in MATERIALS.items():
        c=mat.diffuse_color
        mtl.extend(["newmtl "+name,f"Kd {c[0]:.6f} {c[1]:.6f} {c[2]:.6f}","d 1"])
        # 기존 OBJ importer의 재질 이름 규약과 같은 파일을 함께 제공한다.
        value={"BaseColor":{"X":c[0],"Y":c[1],"Z":c[2],"W":1},"BlendMode":"Opaque",
               "ShadingModel":"DefaultLit","MaterialDomain":"Surface","TwoSided":False,
               "Textures":["",""],"SpecularColor":{"X":.3,"Y":.3,"Z":.3},"Shininess":32}
        (matdir/f"{kind}_Obj_{name}.mat").write_text(json.dumps(value,indent=2)+"\n",encoding="utf-8")
    (OUT/(kind+".mtl")).write_text("\n".join(mtl)+"\n",encoding="utf-8")
    assert min(v.z for v in positions) >= -1
    print(f"{kind}: {len(positions)} vertices, {len(triangles)} triangles, height={max(v.z for v in positions):.1f}")

bpy.context.view_layer.update()
for name, objects in GROUPS.items():
    export(name,objects)

# Source arrangement and preview. Exported game meshes above remain at the origin.
for obj in GROUPS["Melee"]:
    obj.location.y += 150
for obj in GROUPS["Ranged"]:
    obj.location.y -= 150
bpy.ops.mesh.primitive_plane_add(size=1200, location=(0,0,-2))
floor=finish("PreviewFloor","Dark")
bpy.ops.object.camera_add(location=(650,-700,500))
camera=bpy.context.object
camera.rotation_euler=(Vector((0,0,130))-camera.location).to_track_quat("-Z","Y").to_euler()
camera.data.type="ORTHO"
camera.data.ortho_scale=660
camera.data.clip_end=10000
bpy.context.scene.camera=camera
for pos,power,size in [((250,-200,650),15000000,450),((-350,300,450),9000000,400)]:
    bpy.ops.object.light_add(type="AREA",location=pos)
    light=bpy.context.object
    light.data.energy=power
    light.data.shape="DISK"
    light.data.size=size
    light.rotation_euler=(Vector((0,0,130))-light.location).to_track_quat("-Z","Y").to_euler()
scene=bpy.context.scene
scene.render.engine="CYCLES"
scene.cycles.samples=24
scene.render.resolution_x=1000
scene.render.resolution_y=760
scene.render.resolution_percentage=100
scene.world.color=(.18,.18,.18)
scene.render.image_settings.file_format="PNG"
scene.render.filepath=str(OUT/"Preview.png")
bpy.context.preferences.filepaths.save_version=0
bpy.ops.wm.save_as_mainfile(filepath=str(OUT/"LaneMinions.blend"))
bpy.ops.render.render(write_still=True)
