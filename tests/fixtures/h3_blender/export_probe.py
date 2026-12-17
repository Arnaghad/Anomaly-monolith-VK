"""Generate and export the original H3 test rig from a clean Blender scene."""

from pathlib import Path
import struct
import sys

import addon_utils
import bpy

addon, output = map(Path, sys.argv[sys.argv.index('--') + 1:])
sys.path.insert(0, str(addon))

bpy.ops.wm.read_factory_settings(use_empty=True)
io_scene_xray = addon_utils.enable('io_scene_xray', default_set=True)
if io_scene_xray is None:
    raise RuntimeError("could not enable io_scene_xray")
output.mkdir(parents=True, exist_ok=True)
version = io_scene_xray.utils.addon_version_number()
armature = bpy.data.armatures.new('H3 128-bone probe')
rig = bpy.data.objects.new('h3_probe', armature)
bpy.context.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
rig.select_set(True)
rig.xray.version = version
rig.xray.isroot = True

bpy.ops.object.mode_set(mode='EDIT')
for i in range(128):
    bone = armature.edit_bones.new(f'bone_{i:03d}')
    x = -0.22 if i == 95 else 0.22 if i == 127 else 0.0
    z = 0.75 if i in (95, 127) else 0.0
    bone.head = (x, 0, z)
    bone.tail = (x, 0, z + 0.15)
    if i:
        bone.parent = armature.edit_bones[0]
bpy.ops.object.mode_set(mode='OBJECT')
partition = armature.collections.new('default')
for bone in armature.bones:
    partition.assign(bone)
root = armature.bones[0]
root.xray.shape.type = '1'
root.xray.shape.box_rot = (1, 0, 0, 0, 1, 0, 0, 0, 1)
root.xray.shape.box_trn = (0, 0, 0.12)
root.xray.shape.box_hsz = (0.25, 0.08, 0.12)
root.xray.mass.value = 0.5

vertices = []
faces = []
for x, z, width, height in ((0, 0.12, 0.5, 0.24), (-0.22, 0.75, 0.35, 0.35),
                            (0.22, 0.75, 0.35, 0.35), (0, 0.44, 0.20, 0.23)):
    first = len(vertices)
    vertices.extend([(x - width / 2, 0, z - height / 2), (x + width / 2, 0, z - height / 2),
                     (x + width / 2, 0, z + height / 2), (x - width / 2, 0, z + height / 2)])
    faces.append(tuple(range(first, first + 4)))
mesh = bpy.data.meshes.new('probe panels')
mesh.from_pydata(vertices, (), faces)
mesh.uv_layers.new()
for face in mesh.polygons:
    for i, uv in zip(face.loop_indices, ((0, 0), (1, 0), (1, 1), (0, 1))):
        mesh.uv_layers.active.data[i].uv = uv
obj = bpy.data.objects.new('probe panels', mesh)
bpy.context.collection.objects.link(obj)
obj.parent = rig
obj.xray.version = version
obj.xray.isroot = False
obj.modifiers.new('Armature', 'ARMATURE').object = rig
for i, bones in enumerate(((0,), (95,), (127,), (0, 64, 95, 127))):
    for bone_id in bones:
        name = f'bone_{bone_id:03d}'
        group = obj.vertex_groups.get(name) or obj.vertex_groups.new(name=name)
        group.add(list(range(i * 4, i * 4 + 4)), 1.0 / len(bones), 'REPLACE')

material = bpy.data.materials.new('probe material')
material.use_nodes = True
texture = material.node_tree.nodes.new('ShaderNodeTexImage')
texture.image = bpy.data.images.new('probe checker', width=4, height=4)
texture.name = 'h3_probe\\checker'
material.xray.eshader = 'models\\model'
material.xray.flags_twosided = True
mesh.materials.append(material)

animation = bpy.data.actions.new('probe_idle')
animation.use_fake_user = True
rig.animation_data_create().action = animation
motion = rig.xray.motions_collection.add()
motion.name = animation.name
for bone_id, sign in ((95, -1), (127, 1)):
    curve = animation.fcurves.new(f'pose.bones["bone_{bone_id:03d}"].location', index=0)
    for frame, x in ((0, 0.0), (15, 0.26 * sign), (30, 0.0)):
        curve.keyframe_points.insert(frame, x)

bpy.ops.wm.save_as_mainfile(filepath=str(output / 'h3_probe.blend'))
result = bpy.ops.xray_export.ogf_file(filepath=str(output / 'h3_probe.ogf'), fmt_version='cscop',
                                    export_motions=True, texture_name_from_image_path=False)
if result != {'FINISHED'} or not (output / 'h3_probe.ogf').is_file():
    raise RuntimeError(f'Could not export OGF: {result}')

# Uncompressed BGRA DDS used by the game and Vulkan texture loaders.
header = struct.pack('<31I', 124, 0x100f, 4, 4, 16, 0, 0, *([0] * 11),
                     32, 0x41, 0, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000,
                     0x1000, 0, 0, 0, 0)
yellow = bytes((8, 205, 255, 255))
magenta = bytes((227, 41, 155, 255))
pixels = b''.join(yellow if (x + y) % 2 else magenta for y in range(4) for x in range(4))
(output / 'checker.dds').write_bytes(b'DDS ' + header + pixels)
