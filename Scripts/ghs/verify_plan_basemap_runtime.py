"""Run start() in GHS PIE. On success leave the far basemap visible for review."""
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import struct
import time
import traceback

import unreal as u

ROOT = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
OUT = ROOT / 'Saved/GHSPlanBasemap/runtime'
DATA = ROOT / 'Content/GHSTwinUI/data'
_run = None


def package(asset):
    return asset.get_path_name().split('.')[0]


def png_complete(path):
    try:
        with path.open('rb') as stream:
            if stream.read(8) != b'\x89PNG\r\n\x1a\n':
                return False
            stream.seek(-12, 2)
            return stream.read() == b'\x00\x00\x00\x00IEND\xaeB`\x82'
    except (OSError, ValueError):
        return False


def transform_digest(component):
    digest = hashlib.sha256()
    for index in range(component.get_instance_count()):
        t = component.get_instance_transform(index, True)
        p, r, s = t.translation, t.rotation, t.scale3d
        digest.update(struct.pack('<10d', p.x, p.y, p.z, r.x, r.y, r.z, r.w, s.x, s.y, s.z))
    return digest.hexdigest()


class Verify:
    def __init__(self):
        self.editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
        self.world = self.editor.get_game_world()
        self.pc = self.pawn = self.hud = None
        self.originals = {}
        self.initial_method = self.initial_view = None
        self.report = dict(success=False, stage='startup', stages=[], screenshots={})
        self.images = OUT / datetime.now().strftime('%Y%m%d-%H%M%S-%f')
        self.images.mkdir(parents=True)
        self.finished = False
        self.handle = None
        self.deadline = time.monotonic() + 240
        self.generator = self.run()
        self.write()
        self.handle = u.register_slate_post_tick_callback(self.tick)

    def write(self):
        target = OUT / 'report.json'
        pending = OUT / 'report.tmp'
        pending.write_text(json.dumps(self.report, indent=2, ensure_ascii=False), encoding='utf8')
        pending.replace(target)

    def stage(self, name):
        self.report['stage'] = name
        self.write()

    def wait(self, predicate, seconds=30):
        deadline = min(time.monotonic() + seconds, self.deadline)
        while not predicate():
            assert time.monotonic() < deadline, 'Timeout at ' + self.report['stage']
            yield

    def discover(self):
        if not self.world:
            self.world = self.editor.get_game_world()
        if not self.world:
            return False
        self.pc = u.GameplayStatics.get_player_controller(self.world, 0)
        if not self.pc:
            return False
        self.pawn = self.pc.get_controlled_pawn()
        self.hud = self.pc.get_editor_property('twin_hud_widget')
        return bool(self.hud and self.pawn and self.hud.browser_ready and self.hud.get_viewport_pixel_size().x > 0)

    def state(self):
        return json.loads(self.pawn.get_plan_proxy_report())

    def mode(self):
        return json.loads(self.hud.get_scene_controls_state())['viewMode']

    def view(self, name):
        self.hud.command(json.dumps(dict(action='viewMode', value=name)))
        projection = u.CameraProjectionMode.ORTHOGRAPHIC if name == '2d' else u.CameraProjectionMode.PERSPECTIVE
        yield from self.wait(lambda: self.mode() == name and self.pawn.warehouse_camera.projection_mode == projection
                             and not self.pawn.is_pose_transition_active())

    def inventory_groups(self):
        result = {}
        for actor in u.GameplayStatics.get_all_actors_of_class(self.world, u.Actor):
            for component in actor.get_components_by_class(u.HierarchicalInstancedStaticMeshComponent):
                mesh = component.static_mesh
                if mesh and package(mesh) in self.simple:
                    result[component.get_path_name()] = component
        return result

    def read_baseline(self):
        deadline = time.monotonic() + 30
        while True:
            components = self.inventory_groups()
            sources = {package(c.static_mesh) for c in components.values()}
            if len(components) == 35 and sources == self.simple.keys():
                ready = True
                for c in components.values():
                    spec = self.basemap.get(package(c.static_mesh), {})
                    for slot in spec.get('keepOriginalSlots', []):
                        if not isinstance(c.get_material(slot), u.MaterialInstanceDynamic):
                            ready = False
                if ready:
                    break
            assert time.monotonic() < deadline, ('Source groups not ready', len(components), sorted(self.simple.keys() - sources))
            next_check = time.monotonic() + .4
            yield from self.wait(lambda: time.monotonic() >= next_check, 2)
        for path, c in components.items():
            self.originals[path] = dict(component=c, mesh=c.static_mesh, source=package(c.static_mesh),
                                        materials=[c.get_material(i) for i in range(c.get_num_materials())],
                                        count=c.get_instance_count(), transforms=transform_digest(c))
        self.report['originals'] = {path: {key: row[key] for key in ('source', 'count', 'transforms')}
                                    for path, row in self.originals.items()}

    def check_groups(self, method, kind):
        catalog = self.basemap if method == 2 else self.simple
        for path, row in self.originals.items():
            c, source = row['component'], row['source']
            spec = catalog.get(source)
            original = method == 0 or kind == 'near' or spec is None
            expected = source if original else spec[kind]
            assert package(c.static_mesh) == expected, (path, expected, package(c.static_mesh))
            assert c.get_num_materials() == len(row['materials']), path
            slots = range(len(row['materials'])) if original else (spec.get('keepOriginalSlots', []) if method == 2 else [])
            for slot in slots:
                assert c.get_material(slot) == row['materials'][slot], (path, slot, 'material identity changed')
            assert c.get_instance_count() == row['count'] and transform_digest(c) == row['transforms'], path

    def set_scale(self, scale):
        vp = self.hud.get_viewport_pixel_size()
        fov = self.pawn.warehouse_camera.field_of_view
        arm = scale * vp.x / (2 * math.tan(math.radians(fov / 2)))
        self.pawn.transition_to_pose(self.pivot, arm, u.Rotator(pitch=-90, yaw=-90), vp,
                                     u.Vector2D(vp.x * .35, vp.y * .5), True, 0.)

    def tile_actors(self):
        result = {}
        for actor in u.GameplayStatics.get_all_actors_of_class(self.world, u.Actor):
            if actor.get_class() != u.Actor.static_class():
                continue
            count = 0
            for c in actor.get_components_by_class(u.StaticMeshComponent):
                material = c.get_material(0) if c.static_mesh else None
                if isinstance(material, u.MaterialInstanceDynamic):
                    parent = material.get_editor_property('parent')
                    if parent and package(parent) in self.tile_materials:
                        count += 1
            if count:
                result[actor.get_path_name()] = count
        return result

    def settled(self, method, kind, scale):
        state = self.state()
        if self.pawn.is_pose_transition_active() or state['method'] != method:
            return False
        if method == 0:
            return not state['active'] and state['tileCount'] == 0
        count = len(self.basemap if method == 2 else self.simple)
        weight = {'near': 0., 'blend': .5, 'simple': 1.}[kind]
        if (state.get('status') != 'ready' or state.get(kind) != count
                or abs(state['weight'] - weight) > .005 or abs(state['cmPerPixel'] - scale) > .02):
            return False
        if method == 1:
            return state['tileCount'] == 0
        return (abs(state['tileWeight'] - weight) < .005
                and (weight == 0 or state['tileCount'] == self.tile_count))

    def verify_stage(self, name, method, kind, scale):
        self.stage(name)
        self.pawn.set_plan_proxy_method(method)
        if scale is not None:
            self.set_scale(scale)
        yield from self.wait(lambda: self.settled(method, kind, scale), 90)
        self.check_groups(method, kind)
        actors = self.tile_actors()
        state = self.state()
        if method == 2 and kind != 'near':
            assert state['textures'] == self.tile_count * 3 and state['textureNotReady'] == 0, state
            assert state['textureMinWidth'] == 2048 and state['textureMinResidentMips'] == 12, state
        assert sum(actors.values()) == state['tileCount'] and len(actors) <= 1, (actors, state)
        self.report['stages'].append(dict(name=name, tileActors=actors, **state))
        self.write()

    def pose(self):
        assert self.mode() == '2d' and not self.pawn.is_pose_transition_active()
        camera = self.pc.player_camera_manager
        location, rotation = camera.get_camera_location(), camera.get_camera_rotation()
        vp = self.hud.get_viewport_pixel_size()
        width = self.pawn.warehouse_camera.ortho_width
        assert abs(width / vp.x - 14.) < .02 and abs(rotation.pitch + 90.) < .01
        return dict(location=[location.x, location.y, location.z], rotation=[rotation.pitch, rotation.yaw, rotation.roll],
                    viewport=[vp.x, vp.y], orthoWidth=width)

    @staticmethod
    def same_pose(first, second):
        assert first['viewport'] == second['viewport'] and abs(first['orthoWidth'] - second['orthoWidth']) < .02
        assert max(abs(a-b) for a,b in zip(first['location'], second['location'])) < .05, (first, second)
        assert max(abs((a-b+180) % 360-180) for a,b in zip(first['rotation'], second['rotation'])) < .01

    def shot(self, label, method, reference=None, hold_frames=24):
        self.stage('capture_' + label)
        # Let temporal history settle on an unchanged camera and rendering method.
        before = self.pose()
        for _ in range(hold_frames):
            assert self.settled(method, 'simple', 14.)
            self.same_pose(before, self.pose())
            yield
        if reference:
            self.same_pose(reference, before)
        path = self.images / (label + '.png')
        u.SystemLibrary.execute_console_command(self.world, 'Shot filename="' + path.as_posix() + '" -nosuffix', self.pc)
        yield from self.wait(lambda: png_complete(path), 20)
        self.same_pose(before, self.pose())
        with path.open('rb') as stream:
            header = stream.read(24)
        width, height = struct.unpack('>II', header[16:24])
        assert [width, height] == [round(v) for v in before['viewport']], (width, height, before)
        self.report['screenshots'][label] = dict(path=str(path), camera=before, width=width, height=height)
        self.write()
        return before

    def capture_pan(self):
        original = self.pivot
        samples = self.report['pan'] = []
        try:
            for method in (0, 2):
                self.pawn.set_plan_proxy_method(method)
                for index, phase in enumerate((0., .25, .5, .75, 1.)):
                    offset_cm = phase * 14.
                    self.pivot = u.Vector(original.x + offset_cm, original.y, original.z)
                    self.set_scale(14.)
                    yield  # PlayerCameraManager publishes its new POV on the next game tick.
                    yield from self.wait(lambda: self.settled(method, 'simple', 14.), 90)
                    label = f'pan-method{method}-phase{index}'
                    camera = yield from self.shot(label, method, hold_frames=8)
                    samples.append(dict(method=method, phase_px=phase, offset_x_cm=offset_cm,
                                        path=self.report['screenshots'][label]['path'], camera=camera))
                    self.write()
        finally:
            self.pivot = original
            if self.editor.get_game_world() == self.world:
                self.set_scale(14.)

    def run(self):
        yield from self.wait(self.discover, 45)
        self.initial_method = self.pawn.get_editor_property('plan_proxy_method')
        self.initial_view = self.mode()
        assert self.pawn.get_editor_property('enable_plan_proxy'), 'The pawn plan proxy is disabled'
        basemap = json.loads((DATA / 'plan-basemap.json').read_text(encoding='utf-8-sig'))
        simple = json.loads((DATA / 'plan-proxy.json').read_text(encoding='utf-8-sig'))
        self.basemap = {row['source']: row for row in basemap['meshes']}
        self.simple = {row['source']: row for row in simple['meshes']}
        self.tile_count = len(basemap['tiles'])
        self.tile_materials = {row['material'].split('.')[0] for row in basemap['tiles']}
        difference = self.simple.keys() - self.basemap.keys()
        assert (len(self.basemap) == 34 and len(self.simple) == 35 and self.tile_count > 0
                and len(difference) == 1 and next(iter(difference)).endswith('/SM_GHS_Presentation_CargoMid'))
        self.stage('baseline_3d')
        self.pawn.set_plan_proxy_method(0)
        yield from self.view('3d')
        assert self.state()['tileCount'] == 0
        yield from self.read_baseline()
        storage=self.pc.get_component_by_class(u.GHSStorageCapacityComponent)
        assert storage
        def stock_ready():
            state=json.loads(storage.get_report_json())
            bound=state['inventory_bound_slots']
            return bound==48939 and state['inventory_occupied_slots']+state['inventory_empty_slots']==bound
        yield from self.wait(stock_ready,90)
        self.report['inventory']=json.loads(storage.get_report_json())
        self.pawn.set_plan_proxy_method(2)
        yield from self.view('2d')
        yield from self.wait(lambda: self.hud.is_interior_available() and not self.pawn.is_pose_transition_active())
        self.pivot = self.pawn.get_actor_location()
        for name, scale, kind in (('near', 9., 'near'), ('blend', 11.25, 'blend'), ('far', 14., 'simple')):
            yield from self.verify_stage(name, 2, kind, scale)
        yield from self.verify_stage('original_fixed_view', 0, 'near', None)
        camera = yield from self.shot('method0-original', 0)
        yield from self.verify_stage('basemap_fixed_view', 2, 'simple', 14.)
        yield from self.shot('method2-basemap', 2, camera)
        yield from self.capture_pan()
        yield from self.verify_stage('method1_simple', 1, 'simple', 14.)
        yield from self.verify_stage('method0_after_simple', 0, 'near', None)
        yield from self.verify_stage('method2_before_leaving', 2, 'simple', 14.)
        self.stage('restore_3d')
        yield from self.view('3d')
        yield from self.wait(lambda: not self.state()['active'] and self.state()['tileCount'] == 0)
        assert not self.tile_actors(), 'Basemap tile actor still exists after returning to 3D'
        self.check_groups(0, 'near')
        self.report['stages'].append(dict(name='restore_3d', **self.state()))
        yield from self.view('2d')
        yield from self.wait(lambda: self.hud.is_interior_available() and not self.pawn.is_pose_transition_active())
        yield from self.verify_stage('manual_preview', 2, 'simple', 14.)
        self.report.update(success=True, stage='complete', final=self.state(), source_groups=len(self.originals),
                           total_instances=sum(r['count'] for r in self.originals.values()))

    def tick(self, _delta):
        if self.finished:
            return
        try:
            assert time.monotonic() < self.deadline, 'Overall runtime deadline exceeded'
            assert not self.world or self.editor.get_game_world() == self.world, 'PIE world changed'
            next(self.generator)
        except StopIteration:
            self.close()
        except Exception:
            self.report['error'] = traceback.format_exc()
            self.close()

    def close(self):
        if self.finished:
            return
        self.finished = True
        try:
            if self.handle is not None:
                u.unregister_slate_post_tick_callback(self.handle)
                self.handle = None
            if not self.report['success'] and self.initial_method is not None and self.editor.get_game_world() == self.world:
                self.pawn.set_plan_proxy_method(self.initial_method)
                self.hud.command(json.dumps(dict(action='viewMode', value=self.initial_view)))
        except Exception:
            self.report['cleanup_error'] = traceback.format_exc()
        finally:
            self.report['callback_removed'] = self.handle is None
            self.write()


def start():
    global _run
    if _run and not _run.finished:
        _run.report['error'] = 'Superseded by a new verification run'
        _run.close()
    _run = Verify()
    return str(OUT / 'report.json')
