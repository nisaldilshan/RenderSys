#!/usr/bin/env python3
"""Writes RobotArm.gltf and RobotArm.bin, the articulated arm of the InstanceParts example, next to this script.

Each joint of the arm is its own glTF node and mesh, nested from the base to the fingers, so that moving one part
carries every part after it. The node origins sit on the joint axes, so a rotation in a node's local transform turns
the part about its joint.

Uses only the Python standard library and writes the same files every run: python generate_robot_arm.py
"""
import json
import math
import os
import struct

SEGMENTS = 32  # around each cylinder

# glTF is y up and looks along -z, so the arm faces +z, towards a default viewer.
X, Y, Z = (1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)

# Linear base color factors, as glTF stores them
MATERIALS = [
    {"name": "Graphite", "pbrMetallicRoughness": {"baseColorFactor": [0.05, 0.05, 0.055, 1.0],
                                                  "metallicFactor": 0.0, "roughnessFactor": 0.6}},
    {"name": "SafetyOrange", "pbrMetallicRoughness": {"baseColorFactor": [0.9, 0.25, 0.02, 1.0],
                                                      "metallicFactor": 0.0, "roughnessFactor": 0.45}},
    {"name": "LightGrey", "pbrMetallicRoughness": {"baseColorFactor": [0.75, 0.76, 0.78, 1.0],
                                                   "metallicFactor": 0.0, "roughnessFactor": 0.4}},
    {"name": "Steel", "pbrMetallicRoughness": {"baseColorFactor": [0.6, 0.61, 0.63, 1.0],
                                               "metallicFactor": 1.0, "roughnessFactor": 0.3}},
]
GRAPHITE, SAFETY_ORANGE, LIGHT_GREY, STEEL = range(len(MATERIALS))


def add(a, b):
    return tuple(p + q for p, q in zip(a, b))


def scale(a, s):
    return tuple(p * s for p in a)


def sub(a, b):
    return tuple(p - q for p, q in zip(a, b))


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return sum(p * q for p, q in zip(a, b))


def float32(value):
    """The value as the buffer stores it, so that accessor bounds match the data exactly"""
    return struct.unpack("<f", struct.pack("<f", value))[0]


class Mesh:
    """One primitive: flat-shaded boxes and smooth-sided cylinders, in the node's space, wound counterclockwise."""

    def __init__(self, name, material):
        self.name = name
        self.material = material
        self.positions = []
        self.normals = []
        self.indices = []

    def vertex(self, position, normal):
        self.positions.append(tuple(round(c, 6) + 0.0 for c in position))  # + 0.0 turns -0.0 into 0.0
        self.normals.append(tuple(round(c, 6) + 0.0 for c in normal))
        return len(self.positions) - 1

    def box(self, center, size):
        half = scale(size, 0.5)
        # Each face as (normal, u, v) with u x v = normal, so u then v runs counterclockwise seen from outside
        for normal, u, v in ((X, Y, Z), (scale(X, -1), Z, Y), (Y, Z, X), (scale(Y, -1), X, Z),
                             (Z, X, Y), (scale(Z, -1), Y, X)):
            face_center = add(center, tuple(n * h for n, h in zip(normal, half)))
            du = tuple(c * h for c, h in zip(u, half))
            dv = tuple(c * h for c, h in zip(v, half))
            corners = [sub(sub(face_center, du), dv), sub(add(face_center, du), dv),
                       add(add(face_center, du), dv), add(sub(face_center, du), dv)]
            first = len(self.positions)
            for corner in corners:
                self.vertex(corner, normal)
            self.indices += [first, first + 1, first + 2, first, first + 2, first + 3]

    def cylinder(self, axis, center, radius, length):
        # u x v = axis, so increasing angles turn counterclockwise seen from the +axis end
        u, v = {X: (Y, Z), Y: (Z, X), Z: (X, Y)}[axis]
        bottom = sub(center, scale(axis, length / 2))
        top = add(center, scale(axis, length / 2))
        radial = [add(scale(u, math.cos(a)), scale(v, math.sin(a)))
                  for a in (2.0 * math.pi * i / SEGMENTS for i in range(SEGMENTS + 1))]

        side = len(self.positions)
        for r in radial:
            self.vertex(add(bottom, scale(r, radius)), r)
            self.vertex(add(top, scale(r, radius)), r)
        for i in range(SEGMENTS):
            b0, t0, b1, t1 = side + 2 * i, side + 2 * i + 1, side + 2 * i + 2, side + 2 * i + 3
            self.indices += [b0, b1, t1, b0, t1, t0]

        for end, normal in ((top, axis), (bottom, scale(axis, -1))):
            middle = self.vertex(end, normal)
            ring = [self.vertex(add(end, scale(r, radius)), normal) for r in radial]
            for i in range(SEGMENTS):
                if normal == axis:
                    self.indices += [middle, ring[i], ring[i + 1]]
                else:
                    self.indices += [middle, ring[i + 1], ring[i]]

    def check_winding(self):
        for i in range(0, len(self.indices), 3):
            a, b, c = (self.positions[j] for j in self.indices[i:i + 3])
            n = add(add(self.normals[self.indices[i]], self.normals[self.indices[i + 1]]),
                    self.normals[self.indices[i + 2]])
            assert dot(cross(sub(b, a), sub(c, a)), n) > 0.0, f"{self.name}: triangle {i // 3} faces inwards"


def build_meshes():
    base = Mesh("Base", GRAPHITE)
    base.cylinder(Y, (0.0, 0.05, 0.0), 0.32, 0.10)  # plinth
    base.cylinder(Y, (0.0, 0.15, 0.0), 0.24, 0.10)  # column, up to the turret at y = 0.2

    turret = Mesh("Turret", SAFETY_ORANGE)  # turns about y
    turret.cylinder(Y, (0.0, 0.11, 0.0), 0.20, 0.22)
    for side in (-1.0, 1.0):  # the yoke around the shoulder, at y = 0.4
        turret.box((side * 0.15, 0.37, 0.0), (0.04, 0.30, 0.22))

    upper_arm = Mesh("UpperArm", LIGHT_GREY)  # turns about x, at the shoulder
    upper_arm.cylinder(X, (0.0, 0.0, 0.0), 0.11, 0.25)
    upper_arm.box((0.0, 0.45, 0.0), (0.14, 0.90, 0.14))
    upper_arm.cylinder(X, (0.0, 0.90, 0.0), 0.09, 0.22)  # elbow housing

    forearm = Mesh("Forearm", SAFETY_ORANGE)  # turns about x, at the elbow
    forearm.cylinder(X, (0.0, 0.0, 0.0), 0.07, 0.28)
    forearm.box((0.0, 0.375, 0.0), (0.11, 0.75, 0.11))

    wrist = Mesh("Wrist", GRAPHITE)  # turns about y, along the forearm
    wrist.cylinder(Y, (0.0, 0.05, 0.0), 0.08, 0.10)
    wrist.box((0.0, 0.115, 0.0), (0.22, 0.04, 0.10))  # palm, from y = 0.095 to 0.135

    finger = Mesh("Finger", STEEL)  # slides along x; both fingers use this mesh
    finger.box((0.0, 0.065, 0.0), (0.025, 0.15, 0.07))  # its bottom centimeter sits in the palm

    return [base, turret, upper_arm, forearm, wrist, finger]


# name, mesh index, translation, children. Node 0 is the root.
NODES = [
    ("Base", 0, None, [1]),
    ("Turret", 1, (0.0, 0.2, 0.0), [2]),
    ("UpperArm", 2, (0.0, 0.4, 0.0), [3]),
    ("Forearm", 3, (0.0, 0.9, 0.0), [4]),
    ("Wrist", 4, (0.0, 0.75, 0.0), [5, 6]),
    ("FingerLeft", 5, (-0.06, 0.135, 0.0), []),
    ("FingerRight", 5, (0.06, 0.135, 0.0), []),
]


def main():
    meshes = build_meshes()
    binary = bytearray()
    buffer_views, accessors, gltf_meshes = [], [], []

    def append_view(data, target):
        while len(binary) % 4:
            binary.append(0)
        buffer_views.append({"buffer": 0, "byteOffset": len(binary), "byteLength": len(data), "target": target})
        binary.extend(data)
        return len(buffer_views) - 1

    for mesh in meshes:
        mesh.check_winding()
        assert len(mesh.positions) <= 0xFFFF
        positions = b"".join(struct.pack("<3f", *p) for p in mesh.positions)
        normals = b"".join(struct.pack("<3f", *n) for n in mesh.normals)
        indices = struct.pack(f"<{len(mesh.indices)}H", *mesh.indices)

        accessors.append({"bufferView": append_view(positions, 34962), "componentType": 5126,
                          "count": len(mesh.positions), "type": "VEC3",
                          "min": [float32(min(p[i] for p in mesh.positions)) for i in range(3)],
                          "max": [float32(max(p[i] for p in mesh.positions)) for i in range(3)]})
        accessors.append({"bufferView": append_view(normals, 34962), "componentType": 5126,
                          "count": len(mesh.normals), "type": "VEC3"})
        accessors.append({"bufferView": append_view(indices, 34963), "componentType": 5123,
                          "count": len(mesh.indices), "type": "SCALAR"})
        first = len(accessors) - 3
        gltf_meshes.append({"name": mesh.name, "primitives": [{
            "attributes": {"POSITION": first, "NORMAL": first + 1}, "indices": first + 2,
            "material": mesh.material}]})
    while len(binary) % 4:
        binary.append(0)

    nodes = []
    for name, mesh, translation, children in NODES:
        node = {"name": name, "mesh": mesh}
        if translation:
            node["translation"] = list(translation)
        if children:
            node["children"] = children
        nodes.append(node)

    gltf = {
        "asset": {"version": "2.0", "generator": "RenderSys generate_robot_arm.py"},
        "scene": 0,
        "scenes": [{"name": "RobotArm", "nodes": [0]}],
        "nodes": nodes,
        "meshes": gltf_meshes,
        "materials": MATERIALS,
        "accessors": accessors,
        "bufferViews": buffer_views,
        "buffers": [{"uri": "RobotArm.bin", "byteLength": len(binary)}],
    }

    out_dir = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(out_dir, "RobotArm.bin"), "wb") as f:
        f.write(binary)
    with open(os.path.join(out_dir, "RobotArm.gltf"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(gltf, f, indent=2)
        f.write("\n")
    print(f"Wrote RobotArm.gltf and RobotArm.bin ({len(binary)} bytes) to {out_dir}")


if __name__ == "__main__":
    main()
