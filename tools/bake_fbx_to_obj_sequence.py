#!/usr/bin/env python3
"""Bake an FBX animation into a topology-stable OBJ sequence.

Run from Blender, not from normal Python:

    blender -b --python tools/bake_fbx_to_obj_sequence.py -- \
        --fbx dance.fbx --out dance_objs --prefix dancer_ --start 1 --end 120

The output OBJ files are intended for Maggie Stream Converter. The script writes
one combined OBJ per frame from evaluated Blender meshes, with armature/modifier
animation and world transforms applied. Faces and UVs are locked from the first
baked frame so later frames cannot change the index layout used by MPT.
"""

from __future__ import annotations

import argparse
import fnmatch
import hashlib
import sys
from pathlib import Path

try:
    import bpy
    from bpy_extras.io_utils import axis_conversion
except ImportError as exc:  # pragma: no cover - this is meant for Blender.
    raise SystemExit(
        "This script must run inside Blender. Use: blender -b --python tools/bake_fbx_to_obj_sequence.py -- ..."
    ) from exc


AXIS_CHOICES = ("X", "Y", "Z", "-X", "-Y", "-Z")


def script_argv() -> list[str]:
    """Return arguments passed after Blender's -- separator."""
    argv = sys.argv
    if "--" not in argv:
        return []
    return argv[argv.index("--") + 1 :]


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Bake FBX animation frames to OBJ files for Maggie Stream Converter."
    )
    parser.add_argument("--fbx", required=True, help="Input FBX file.")
    parser.add_argument("--out", help="Output directory for baked OBJ frames.")
    parser.add_argument(
        "--prefix",
        help="Output filename prefix. Defaults to the FBX filename stem plus underscore.",
    )
    parser.add_argument("--start", type=int, help="First Blender frame to bake. Defaults to imported scene start.")
    parser.add_argument("--end", type=int, help="Last Blender frame to bake. Defaults to imported scene end.")
    parser.add_argument("--step", type=int, default=1, help="Frame step. Default: 1.")
    parser.add_argument("--zero-pad", type=int, default=4, help="Frame number zero padding. Default: 4.")
    parser.add_argument(
        "--objects",
        default="",
        help="Comma-separated mesh object names or wildcards to bake, e.g. Body,Hair*. Default: all meshes.",
    )
    parser.add_argument(
        "--scale",
        type=float,
        default=1.0,
        help="Multiply exported vertex positions by this value. Default: 1.0.",
    )
    parser.add_argument(
        "--forward-axis",
        choices=AXIS_CHOICES,
        default="-Z",
        help="OBJ export forward axis, matching Blender's OBJ exporter. Default: -Z.",
    )
    parser.add_argument(
        "--up-axis",
        choices=AXIS_CHOICES,
        default="Y",
        help="OBJ export up axis, matching Blender's OBJ exporter. Default: Y.",
    )
    parser.add_argument(
        "--list-objects",
        action="store_true",
        help="Import the FBX and print mesh object names, then exit.",
    )
    parser.add_argument(
        "--scene-info",
        action="store_true",
        help="Import the FBX, print FRAME_START/FRAME_END and mesh names, then exit.",
    )
    parser.add_argument(
        "--no-topology-check",
        action="store_true",
        help="Skip diagnostic topology comparisons. The writer still requires each frame to match the first frame's vertex count.",
    )
    parser.add_argument(
        "--strict-topology-check",
        action="store_true",
        help="Also require Blender's evaluated triangle and UV loop layout to stay unchanged. The exported OBJ layout is still locked to the first frame.",
    )
    parser.add_argument("--verbose", action="store_true", help="Print selected objects and frame paths.")

    args = parser.parse_args(script_argv())
    if args.step <= 0:
        parser.error("--step must be greater than zero")
    if args.zero_pad < 1:
        parser.error("--zero-pad must be greater than zero")
    if args.forward_axis[-1] == args.up_axis[-1]:
        parser.error("--forward-axis and --up-axis cannot use the same axis")
    if not args.list_objects and not args.scene_info and not args.out:
        parser.error("--out is required unless --list-objects or --scene-info is used")
    return args


def clear_scene() -> None:
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete()


def import_fbx(path: Path) -> None:
    if not path.is_file():
        raise RuntimeError(f"FBX file not found: {path}")
    bpy.ops.import_scene.fbx(filepath=str(path))


def mesh_objects() -> list:
    return sorted(
        [obj for obj in bpy.context.scene.objects if obj.type == "MESH"],
        key=lambda item: item.name.lower(),
    )


def select_mesh_objects(patterns: str) -> list:
    objects = mesh_objects()
    if not patterns.strip():
        return objects

    selected = []
    missing = []
    for raw_pattern in patterns.split(","):
        pattern = raw_pattern.strip()
        if not pattern:
            continue
        matches = [obj for obj in objects if fnmatch.fnmatchcase(obj.name, pattern)]
        if not matches:
            missing.append(pattern)
            continue
        for obj in matches:
            if obj not in selected:
                selected.append(obj)

    if missing:
        available = ", ".join(obj.name for obj in objects)
        raise RuntimeError(
            "No mesh object matched: " + ", ".join(missing) + "\nAvailable meshes: " + available
        )
    return selected


def clean_obj_name(name: str) -> str:
    cleaned = "".join(ch if ch.isalnum() or ch in "_.-" else "_" for ch in name)
    return cleaned or "mesh"


def write_float(value: float) -> str:
    return f"{value:.9g}"


def progress(current: int, total: int, label: str, newline: bool = False) -> None:
    slots = 10
    filled = int(round((current / max(total, 1)) * slots))
    filled = max(0, min(slots, filled))
    line = f"[{('=' * filled)}{('-' * (slots - filled))}] {current}/{total} {label}"
    previous_len = getattr(progress, "_previous_len", 0)
    sys.stdout.write("\r" + line + (" " * max(0, previous_len - len(line))))
    if newline or current >= total:
        sys.stdout.write("\n")
        setattr(progress, "_previous_len", 0)
    else:
        setattr(progress, "_previous_len", len(line))
    sys.stdout.flush()


def object_frame_signature(mesh_obj, mesh) -> dict:
    digest = hashlib.sha1()
    for tri in mesh.loop_triangles:
        digest.update(",".join(str(int(v)) for v in tri.vertices).encode("ascii"))
        digest.update(b";")
        digest.update(",".join(str(int(loop)) for loop in tri.loops).encode("ascii"))
        digest.update(b"|")

    return {
        "name": mesh_obj.name,
        "vertices": len(mesh.vertices),
        "loops": len(mesh.loops),
        "triangles": len(mesh.loop_triangles),
        "has_uv": bool(mesh.uv_layers.active),
        "triangle_digest": digest.hexdigest(),
    }


def mpt_vertex_signature(frame_signature: tuple) -> tuple:
    return tuple((item["name"], item["vertices"]) for item in frame_signature)


def strict_topology_signature(frame_signature: tuple) -> tuple:
    return tuple(
        (
            item["name"],
            item["vertices"],
            item["loops"],
            item["triangles"],
            item["has_uv"],
            item["triangle_digest"],
        )
        for item in frame_signature
    )


def topology_item_summary(item: dict) -> str:
    uv = "yes" if item["has_uv"] else "no"
    return (
        f"{item['name']}: vertices={item['vertices']}, "
        f"triangles={item['triangles']}, loops={item['loops']}, uv={uv}"
    )


def topology_change_report(expected: tuple, actual: tuple, strict: bool) -> str:
    lines = ["Frame layout differs from the first baked frame:"]
    count = max(len(expected), len(actual))

    for index in range(count):
        if index >= len(expected):
            lines.append(f"  + Extra mesh at slot {index}: {topology_item_summary(actual[index])}")
            continue
        if index >= len(actual):
            lines.append(f"  - Missing mesh at slot {index}: {topology_item_summary(expected[index])}")
            continue

        before = expected[index]
        after = actual[index]
        if before["name"] != after["name"]:
            lines.append(f"  * Mesh slot {index} changed name: {before['name']} -> {after['name']}")
        if before["vertices"] != after["vertices"]:
            lines.append(
                f"  * {before['name']} vertex count changed: "
                f"{before['vertices']} -> {after['vertices']}"
            )
        if strict:
            if before["triangles"] != after["triangles"]:
                lines.append(
                    f"  * {before['name']} triangle count changed: "
                    f"{before['triangles']} -> {after['triangles']}"
                )
            if before["loops"] != after["loops"]:
                lines.append(
                    f"  * {before['name']} loop/UV count changed: "
                    f"{before['loops']} -> {after['loops']}"
                )
            if before["has_uv"] != after["has_uv"]:
                lines.append(f"  * {before['name']} UV presence changed")
            if before["triangle_digest"] != after["triangle_digest"]:
                lines.append(f"  * {before['name']} triangle/UV loop order changed")

    if len(lines) == 1:
        lines.append("  * The checked signature changed, but no simple count difference was found.")
    return "\n".join(lines)


def evaluated_mesh(eval_obj, depsgraph):
    try:
        return eval_obj.to_mesh(preserve_all_data_layers=True, depsgraph=depsgraph)
    except TypeError:
        return eval_obj.to_mesh(depsgraph=depsgraph)


def object_topology_template(mesh_obj, mesh) -> dict:
    uv_layer = mesh.uv_layers.active.data if mesh.uv_layers.active else None
    uvs = []
    if uv_layer is not None:
        for loop in mesh.loops:
            uv = uv_layer[loop.index].uv
            uvs.append((float(uv.x), float(uv.y)))

    triangles = []
    for tri in mesh.loop_triangles:
        triangles.append(
            (
                tuple(int(vertex_index) for vertex_index in tri.vertices),
                tuple(int(loop_index) for loop_index in tri.loops),
            )
        )

    return {
        "name": mesh_obj.name,
        "vertices": len(mesh.vertices),
        "loops": len(mesh.loops),
        "has_uv": uv_layer is not None,
        "uvs": tuple(uvs),
        "triangles": tuple(triangles),
    }


def capture_topology_templates(frame: int, objects: list) -> tuple[tuple, tuple]:
    scene = bpy.context.scene
    scene.frame_set(frame)
    depsgraph = bpy.context.evaluated_depsgraph_get()

    templates = []
    topology = []
    for obj in objects:
        eval_obj = obj.evaluated_get(depsgraph)
        mesh = evaluated_mesh(eval_obj, depsgraph)
        try:
            mesh.calc_loop_triangles()
            topology.append(object_frame_signature(obj, mesh))
            templates.append(object_topology_template(obj, mesh))
        finally:
            eval_obj.to_mesh_clear()

    return tuple(templates), tuple(topology)


def validate_template_match(template: dict, mesh_obj, mesh, frame: int) -> None:
    if template["name"] != mesh_obj.name:
        raise RuntimeError(
            f"Mesh slot changed while baking frame {frame}: "
            f"{template['name']} -> {mesh_obj.name}"
        )
    if len(mesh.vertices) != template["vertices"]:
        raise RuntimeError(
            f"MPT vertex layout changed at frame {frame}: {mesh_obj.name} "
            f"vertex count {template['vertices']} -> {len(mesh.vertices)}"
        )


def write_frame_obj(
    path: Path,
    frame: int,
    objects: list,
    topology_templates: tuple,
    scale: float,
    export_matrix,
) -> tuple:
    scene = bpy.context.scene
    scene.frame_set(frame)
    depsgraph = bpy.context.evaluated_depsgraph_get()

    topology = []
    vertex_offset = 1
    uv_offset = 1

    with path.open("w", encoding="utf-8", newline="\n") as out:
        out.write("# Baked from FBX by Maggie Stream Converter tool\n")
        out.write(f"# Frame {frame}\n")

        for obj, template in zip(objects, topology_templates):
            eval_obj = obj.evaluated_get(depsgraph)
            mesh = evaluated_mesh(eval_obj, depsgraph)
            try:
                mesh.calc_loop_triangles()
                topology.append(object_frame_signature(obj, mesh))
                validate_template_match(template, obj, mesh, frame)

                matrix = eval_obj.matrix_world

                out.write(f"\no {clean_obj_name(obj.name)}\n")
                for vertex in mesh.vertices:
                    pos = export_matrix @ (matrix @ vertex.co)
                    out.write(
                        "v "
                        + write_float(pos.x * scale)
                        + " "
                        + write_float(pos.y * scale)
                        + " "
                        + write_float(pos.z * scale)
                        + "\n"
                    )

                if template["has_uv"]:
                    for uv_x, uv_y in template["uvs"]:
                        out.write("vt " + write_float(uv_x) + " " + write_float(uv_y) + "\n")

                for vertices, loops in template["triangles"]:
                    parts = []
                    for vertex_index, loop_index in zip(vertices, loops):
                        position_index = vertex_offset + int(vertex_index)
                        if template["has_uv"]:
                            texcoord_index = uv_offset + int(loop_index)
                            parts.append(f"{position_index}/{texcoord_index}")
                        else:
                            parts.append(str(position_index))
                    out.write("f " + " ".join(parts) + "\n")

                vertex_offset += len(mesh.vertices)
                if template["has_uv"]:
                    uv_offset += len(template["uvs"])
            finally:
                eval_obj.to_mesh_clear()

    return tuple(topology)


def frame_range(start: int, end: int, step: int) -> list[int]:
    if end < start:
        raise RuntimeError(f"End frame {end} is before start frame {start}")
    return list(range(start, end + 1, step))


def main() -> int:
    args = parse_args()
    fbx_path = Path(args.fbx).expanduser().resolve()

    clear_scene()
    import_fbx(fbx_path)

    scene = bpy.context.scene
    objects = select_mesh_objects(args.objects)
    if not objects:
        raise RuntimeError("The FBX did not import any mesh objects")

    if args.scene_info:
        print(f"FRAME_START={int(scene.frame_start)}")
        print(f"FRAME_END={int(scene.frame_end)}")
        print("Mesh objects:")
        for obj in objects:
            print("  " + obj.name)
        return 0

    if args.list_objects:
        print("Mesh objects:")
        for obj in objects:
            print("  " + obj.name)
        return 0

    start = args.start if args.start is not None else int(scene.frame_start)
    end = args.end if args.end is not None else int(scene.frame_end)
    frames = frame_range(start, end, args.step)
    out_dir = Path(args.out).expanduser().resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    prefix = args.prefix if args.prefix is not None else fbx_path.stem + "_"
    export_matrix = axis_conversion(to_forward=args.forward_axis, to_up=args.up_axis).to_4x4()

    if args.verbose:
        print("Selected meshes:")
        for obj in objects:
            print("  " + obj.name)

    print(f"Baking {len(frames)} frame(s) from {fbx_path}")
    print(f"Output: {out_dir}")
    print(f"Axes: forward {args.forward_axis}, up {args.up_axis}")
    print(f"Topology: locked from frame {frames[0]}")

    topology_templates, expected_topology = capture_topology_templates(frames[0], objects)
    expected_check_signature = (
        strict_topology_signature(expected_topology)
        if args.strict_topology_check
        else mpt_vertex_signature(expected_topology)
    )
    for index, frame in enumerate(frames, start=1):
        output_path = out_dir / f"{prefix}{frame:0{args.zero_pad}d}.obj"
        topology = write_frame_obj(
            output_path,
            frame,
            objects,
            topology_templates,
            args.scale,
            export_matrix,
        )
        check_signature = (
            strict_topology_signature(topology)
            if args.strict_topology_check
            else mpt_vertex_signature(topology)
        )

        if not args.no_topology_check and check_signature != expected_check_signature:
            check_name = "Strict topology" if args.strict_topology_check else "MPT vertex layout"
            raise RuntimeError(
                check_name
                + " changed at frame "
                + str(frame)
                + ".\n"
                + topology_change_report(expected_topology, topology, args.strict_topology_check)
            )

        progress(index, len(frames), output_path.name, newline=args.verbose)
        if args.verbose:
            print("  wrote " + str(output_path))

    print("Done. OBJ sequence is ready for Maggie Stream Converter.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print("ERROR: " + str(error), file=sys.stderr)
        raise SystemExit(1)
