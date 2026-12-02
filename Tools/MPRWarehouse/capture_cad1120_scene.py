"""Six fixed native views of the CAD1120 edits, without frame sequences or saves."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).parent))
import verify_mpr_full_sorter_runtime as v

VIEWS = [
    ('interior', (-1800, 0, 0), 34000, -65, -90),
    ('packing', (11800, -5500, 0), 8000, -70, 90),
    ('sf_junction', (10000, -5640, 50), 1700, -55, -130),
    ('intake', (-2200, 6000, 0), 5800, -65, -90),
    ('supply', (-11113, -934, 0), 4000, -55, 0),
    ('rack_type', (-17599, 4918, 200), 3000, -65, 180),
]


def run():
    yield from v.wait('discover', v.discover, 60)
    v.sim.set_panel_visible(False)
    v.sim.focus_machine(0)
    yield from v.wait('open_roof', lambda: v.roof.is_interior_available()
                      and not v.pawn.is_pose_transition_active(), 25)
    v.console('DisableAllScreenMessages')
    v.console('t.IdleWhenNotForeground 0')
    v.console('Slate.bAllowThrottling 0')
    cameras = v.pawn.get_components_by_class(v.u.CameraComponent)
    assert len(cameras) == 1
    cameras[0].set_field_of_view(60)
    views = VIEWS
    if '-CAD1120RackView' in v.u.SystemLibrary.get_command_line():
        views = [row for row in VIEWS if row[0] == 'rack_type']
    for name, target, distance, pitch, yaw in views:
        v.pawn.focus_on_target(v.u.Vector(*target), distance,
            v.u.Rotator(pitch=pitch, yaw=yaw), v.u.Vector2D(1920, 1080),
            v.u.Vector2D(960, 540), 0)
        yield from v.pause(6)
        v.pawn.freeze_current_pose()
        pose = v.camera()
        path = v.OUT / (name + '.png')
        v.console('Shot filename="' + path.as_posix() + '" -nosuffix')
        yield from v.wait(name, lambda: v.timing.png_ready(path), 15)
        assert list(v.pc.get_viewport_size()) == [1920, 1080]
        assert v.same_pose(pose, v.camera())
        v.report['captures'].append(dict(name=name, path=str(path), camera=pose))
    v.report.update(success=True, stage='complete',
        scope='Fixed 1920x1080 views of the existing MPR level; camera and assets are not saved.')


v.BASE = v.ROOT / 'Saved/MPR/cad_revision_1120/scene_views'
v.run = run
if __name__ == '__main__':
    v.main()
