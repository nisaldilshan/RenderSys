# Robot Arm

An articulated arm, made for the InstanceParts example to pose parts of single instances
(`Scene::SetInstancePartTransform`). Each joint is its own node and mesh, nested from the base to the fingers, so
moving a part carries every part after it.

```
Base                    mesh "Base"
└── Turret              mesh "Turret": turns about y
    └── UpperArm        mesh "UpperArm": turns about x, at the shoulder
        └── Forearm     mesh "Forearm": turns about x, at the elbow
            └── Wrist   mesh "Wrist": turns about y, along the forearm
                ├── FingerLeft    mesh "Finger": slides along x
                └── FingerRight   mesh "Finger" again
```

Units are meters, y is up, and the arm faces +z. Each node's origin is on its joint axis and its transform is a
translation only, so a rotation applied after it turns the part about its joint. In the model's pose the arm points
straight up and is about 2.5 m tall.

The four materials are plain colors, with no textures. Each mesh has one primitive.

## Regenerating

`generate_robot_arm.py` writes `RobotArm.gltf` and `RobotArm.bin`, using only the Python 3 standard library. Edit the
script rather than the generated files, then run `python generate_robot_arm.py`. It writes the same files every time.

## Legal

Made for RenderSys, under the same MIT License as the rest of the repository (see `LICENSE` at its root). It contains
no third-party content.
