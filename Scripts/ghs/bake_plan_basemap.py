"""Bake ground colour, static colour and world height from supplied PIE components.

Import this module, then call smoke(...) before start(...). Capture runs in PIE
and retains unsaved texture objects. After stage='captured', end PIE and call
finalize_assets() to save only those generated textures and mark success. No map
or source asset is saved and no input component is modified. The caller owns the
static capture duplicates, excludes inventory, and creates the display planes.

Pitch=-90/Yaw=-90 means image right is world +X and image DOWN is world +Y.
Plane UV (umin,vmin) therefore belongs at world (xmin,ymin), not (xmin,ymax).
Each texture contains a real neighbouring-scene gutter, not duplicated edge
pixels. Very coarse mips can outgrow a small gutter; increase gutter or check
tile seams at the maximum supported overview scale.
"""
import json
import math
import time
import traceback
from pathlib import Path

import unreal as u


OWNER = 'ghs-plan-basemap-v1'
ASSET_ROOT = '/Game/GHSZcoolSmartFactory/PlanBasemapTrial/Textures'
LAYERS = ('ground', 'static', 'depth')
DEPTH_FAR_CM = 10000.
DEPTH_HEIGHT_MATERIAL = '/Game/GHSZcoolSmartFactory/PlanBasemapTrial/Materials/M_BakeDepthHeight'
_run = globals().get('_run')  # Retain pending textures across importlib.reload.

# FWarehousePlanRendering excludes scene captures, so repeat its exact shadow
# and AO flags here. Disable temporal/history and exposure only for this capture.
DISABLED_FLAGS = (
    'DynamicShadows', 'ContactShadows', 'CapsuleShadows',
    'RayTracedDistanceFieldShadows', 'AmbientOcclusion', 'ScreenSpaceAO',
    'DistanceFieldAO', 'LumenShortRangeAmbientOcclusion', 'EyeAdaptation',
    'TemporalAA', 'AntiAliasing', 'MotionBlur', 'Bloom', 'LensFlares',
    'Decals', 'Particles', 'Niagara', 'TextRender', 'BillboardSprites',
    'CompositeEditorPrimitives', 'SelectionOutline', 'ModeWidgets', 'CameraFrustums',
)


def tile_layout(bounds, floor_z, texel_cm=2., texture_size=2048, gutter=64):
    """Pure arithmetic: exact requested bounds, including partial edge tiles."""
    bounds = [float(value) for value in bounds]
    assert len(bounds) == 4 and all(math.isfinite(value) for value in bounds)
    xmin, ymin, xmax, ymax = bounds
    assert xmin < xmax and ymin < ymax
    assert math.isfinite(floor_z) and math.isfinite(texel_cm) and texel_cm > 0
    assert isinstance(texture_size, int) and texture_size >= 64
    assert texture_size & (texture_size-1) == 0, 'Texture size must be a power of two.'
    assert isinstance(gutter, int) and 0 < gutter < texture_size//4
    core = texture_size - 2*gutter
    span = core * texel_cm
    result = []
    for iy in range(math.ceil((ymax-ymin)/span)):
        for ix in range(math.ceil((xmax-xmin)/span)):
            x, y = xmin+ix*span, ymin+iy*span
            width, height = min(span, xmax-x), min(span, ymax-y)
            result.append({
                'index': [ix, iy], 'bounds': [x, y, x+width, y+height],
                'center': [x+width*.5, y+height*.5, float(floor_z)],
                'size': [width, height],
                'capture_center_xy': [x+span*.5, y+span*.5],
                'uv': [gutter/texture_size, gutter/texture_size,
                       (gutter+width/texel_cm)/texture_size,
                       (gutter+height/texel_cm)/texture_size],
                'ground': None, 'static': None, 'depth': None,
            })
    return result


def _components(values, world, label):
    result, seen = [], set()
    for component in values:
        assert isinstance(component, u.PrimitiveComponent), (label, component)
        assert component.get_world() == world, (label, 'Component belongs to another world.')
        path = component.get_path_name()
        if path not in seen:
            result.append(component)
            seen.add(path)
    assert result, label+' must contain at least one component.'
    return result


class Bake:
    def __init__(self, world, ground_components, static_components, bounds, floor_z,
                 texel_cm, texture_size, gutter, capture_height, asset_root,
                 manifest_path, overwrite, only_first_tile, compression, depth_compression):
        assert world and u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world() == world, 'Pass the active PIE world.'
        assert math.isfinite(capture_height) and capture_height > 0
        assert asset_root.startswith('/Game/GHSZcoolSmartFactory/PlanBasemapTrial/') and '..' not in asset_root, 'Use an isolated PlanBasemapTrial output folder.'
        self.world = world
        self.ground = _components(ground_components, world, 'ground_components')
        self.structure = _components(static_components, world, 'static_components')
        assert not set(c.get_path_name() for c in self.ground).intersection(
            c.get_path_name() for c in self.structure), 'Ground/static component lists must be disjoint.'
        self.combined = self.ground + self.structure
        self.floor_z, self.capture_height = float(floor_z), float(capture_height)
        self.capture_z = self.floor_z + self.capture_height
        self.texel_cm, self.texture_size = float(texel_cm), texture_size
        self.asset_root, self.overwrite = asset_root.rstrip('/'), bool(overwrite)
        self.compression = compression
        self.depth_compression = depth_compression
        self.root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
        self.out = Path(manifest_path) if manifest_path else self.root/'Saved/GHSPlanBasemap/tiles.json'
        self.tiles = tile_layout(bounds, floor_z, texel_cm, texture_size, gutter)
        if only_first_tile:
            self.tiles = self.tiles[:1]
        self.actor = self.capture = self.rt = self.handle = None
        self.depth_rt = self.height_rt = self.depth_mid = None
        self.finished = False
        self.callback_removed = False
        self.textures = []
        self.pending_metadata = {}
        self.started = time.monotonic()
        self.deadline = self.started + max(180., len(self.tiles)*60.)
        self.report = {
            'schemaVersion': 1, 'owner': OWNER, 'success': False, 'stage': 'starting',
            'capture_complete': False, 'finalized': False,
            'bounds': list(map(float, bounds)), 'floor_z': self.floor_z,
            'capture_z': self.capture_z, 'capture_height': self.capture_height,
            'layers': list(LAYERS),
            'texel_cm': self.texel_cm, 'texture_size': texture_size,
            'core_pixels': texture_size-2*gutter, 'gutter_pixels': gutter,
            'capture_source': 'SCS_SCENE_COLOR_HDR_NO_ALPHA', 'capture_pre_exposure': 1.,
            'capture_rotation': {'pitch': -90., 'yaw': -90., 'roll': 0.},
            'uv_axes': {'u': '+worldX', 'v': '+worldY (image down)'},
            'render_target_format': 'RGBA16f', 'compression': str(compression),
            'depth': {'capture_source': 'SCS_SCENE_DEPTH', 'channel': 'R', 'units': 'cm',
                      'encoding': 'world_height_cm', 'world_z_formula': 'depth_texture_R',
                      'conversion_formula': 'CaptureZ - raw_scene_depth_R',
                      'raw_depth_format': 'R32F or RGBA32F',
                      'height_material': DEPTH_HEIGHT_MATERIAL,
                      'near_cm': 0., 'far_cm': DEPTH_FAR_CM,
                      'valid_height_min_cm': -1000.,
                      'pixel_depth_offset_formula': 'CaptureZ - max(height_R, floor_z)',
                      'compression': str(depth_compression), 'sample_mip': 0,
                      'filter': 'TF_NEAREST',
                      'precision_note': 'Raw depth is float32 before subtraction. R16F world height spacing is at most 0.5cm over 0..900cm; use mip0 point sampling.'},
            'mip_gen_settings': 'TMGS_SIMPLE_AVERAGE', 'mips_expected': int(math.log2(texture_size))+1,
            # GetNumMips is not exposed to Python in this engine. Do not present
            # the expected mip count or resident-memory query as a measured count.
            'mips_actual': None, 'mips_count_verified': False,
            'show_flags_disabled': list(DISABLED_FLAGS), 'tiles': [], 'textures': {},
            'ground_components': [c.get_path_name() for c in self.ground],
            'static_components': [c.get_path_name() for c in self.structure],
            'cleanup_errors': [],
        }
        self._preflight_paths()
        self.generator = self._generate()
        try:
            self._create_capture()
            self._write()
            self.handle = u.register_slate_post_tick_callback(self.tick)
        except Exception:
            self.report.update(stage='failed', error=traceback.format_exc())
            self.finish()
            raise

    def _path(self, tile, layer):
        ix, iy = tile['index']
        return self.asset_root+'/T_PlanTile_'+str(ix)+'_'+str(iy)+'_'+layer

    def _disk_path(self, package):
        assert package.startswith('/Game/') and '..' not in package
        return self.root/'Content'/(package.removeprefix('/Game/')+'.uasset')

    def _find_texture(self, package):
        # EditorAssetLibrary rejects even reads during PIE. Check loaded objects
        # first: a preceding smoke attempt may have created an unsaved package.
        # Ignoring that package lets CreateUniqueAssetName create duplicate assets.
        object_path = package+'.'+package.rsplit('/', 1)[1]
        texture = u.find_object(None, object_path)
        if texture is None and self._disk_path(package).is_file():
            texture = u.load_asset(package)
            assert texture is not None, 'Existing texture file could not be loaded: '+package
        if texture is not None:
            assert isinstance(texture, u.Texture2D), ('Output path contains another asset type', package)
            assert texture.get_path_name().split('.')[0] == package, ('Redirected output path', package)
        return texture

    def _preflight_paths(self):
        for tile in self.tiles:
            for layer in LAYERS:
                path = self._path(tile, layer)
                existing = self._find_texture(path)
                if existing is not None:
                    assert self.overwrite, 'Existing texture; opt into overwrite or choose another asset_root: '+path

    def _create_capture(self):
        x, y = self.tiles[0]['capture_center_xy']
        transform = u.Transform(location=u.Vector(x, y, self.floor_z+self.capture_height),
                                rotation=u.Rotator(pitch=-90., yaw=-90., roll=0.))
        # Spawn through the UE bridge's level.place_actor(world='pie') first.
        # Blueprint-internal deferred spawn is not exposed to this Python build.
        self.actor = next((a for a in u.GameplayStatics.get_all_actors_of_class(self.world,u.SceneCapture2D)
                           if a.get_actor_label()=='GHS_BasemapBake'),None)
        assert self.actor, 'Create one PIE SceneCapture2D labelled GHS_BasemapBake before starting.'
        self.actor.set_actor_transform(transform,False,True)
        self.capture = self.actor.get_component_by_class(u.SceneCaptureComponent2D)
        assert self.capture
        settings = {
            'capture_every_frame': False, 'capture_on_movement': False,
            'always_persist_rendering_state': False,
            'primitive_render_mode': u.SceneCapturePrimitiveRenderMode.PRM_USE_SHOW_ONLY_LIST,
            'capture_source': u.SceneCaptureSource.SCS_SCENE_COLOR_HDR_NO_ALPHA,
            'projection_type': u.CameraProjectionMode.ORTHOGRAPHIC,
            'ortho_width': self.texture_size*self.texel_cm,
            'auto_calculate_ortho_planes': False, 'update_ortho_planes': False,
            'use_camera_height_as_view_target': False,
            'max_view_distance_override': self.capture_height+2000.,
            'post_process_blend_weight': 1., 'use_ray_tracing_if_enabled': False,
            'enable_orthographic_tiling': False, 'render_in_main_renderer': False,
            'main_view_camera': False, 'main_view_family': False,
            'main_view_resolution': False, 'overscan': 0.,
        }
        for key, value in settings.items():
            self.capture.set_editor_property(key, value)
        flags = []
        for name in DISABLED_FLAGS:
            flag = u.EngineShowFlagsSetting()
            flag.set_editor_property('show_flag_name', name)
            flag.set_editor_property('enabled', False)
            flags.append(flag)
        self.capture.set_editor_property('show_flag_settings',flags)
        pp = self.capture.get_editor_property('post_process_settings')
        for key, value in {'ambient_occlusion_intensity': 0., 'motion_blur_amount': 0.,
                           'auto_exposure_min_brightness': 0.,
                           'auto_exposure_max_brightness': 0., 'auto_exposure_bias': 0.}.items():
            pp.set_editor_property('override_'+key, True)
            pp.set_editor_property(key, value)
        self.capture.set_editor_property('post_process_settings', pp)
        self.rt = u.RenderingLibrary.create_render_target2d(
            self.world, self.texture_size, self.texture_size,
            u.TextureRenderTargetFormat.RTF_RGBA16F, u.LinearColor(0., 0., 0., 1.), False, False)
        assert self.rt
        # RGBA16f uses linear storage; bForceLinearGamma is native-only here.
        self.capture.set_editor_property('texture_target', self.rt)
        self._show_components(self.ground)
        # Do not subtract CaptureZ after first quantizing 3000cm scene depth to
        # half float: that would retain its 2cm steps. Keep raw depth float32,
        # subtract on the GPU, then store the much smaller world height in R16F.
        raw_format = getattr(u.TextureRenderTargetFormat, 'RTF_R32F', u.TextureRenderTargetFormat.RTF_RGBA32F)
        height_format = getattr(u.TextureRenderTargetFormat, 'RTF_R16F', u.TextureRenderTargetFormat.RTF_RGBA16F)
        self.depth_rt = u.RenderingLibrary.create_render_target2d(
            self.world, self.texture_size, self.texture_size, raw_format,
            u.LinearColor(DEPTH_FAR_CM, 0., 0., 0.), False, False)
        self.height_rt = u.RenderingLibrary.create_render_target2d(
            self.world, self.texture_size, self.texture_size, height_format,
            u.LinearColor(self.capture_z-DEPTH_FAR_CM, 0., 0., 0.), False, False)
        assert self.depth_rt and self.height_rt
        self.depth_rt.set_editor_property('filter', u.TextureFilter.TF_NEAREST)
        self.height_rt.set_editor_property('filter', u.TextureFilter.TF_NEAREST)
        parent = u.load_asset(DEPTH_HEIGHT_MATERIAL)
        assert parent, 'Create M_BakeDepthHeight before starting the capture.'
        self.depth_mid = u.MaterialLibrary.create_dynamic_material_instance(self.world, parent)
        assert self.depth_mid
        self.depth_mid.set_texture_parameter_value('SceneDepthTexture', self.depth_rt)
        self.depth_mid.set_scalar_parameter_value('CaptureZ', self.capture_z)
        self.report['depth'].update(raw_depth_format=str(raw_format), height_target_format=str(height_format))

    def _show_components(self,components):
        self.capture.clear_show_only_components()
        for component in components:self.capture.show_only_component(component)

    def _capture_layer(self, tile, layer):
        x, y = tile['capture_center_xy']
        self.actor.set_actor_location(u.Vector(x, y, self.capture_z), False, True)
        self._show_components(self.ground if layer == 'ground' else self.combined)
        depth = layer == 'depth'
        target = self.depth_rt if depth else self.rt
        self.capture.set_editor_property('texture_target', target)
        self.capture.set_editor_property('capture_source',
            u.SceneCaptureSource.SCS_SCENE_DEPTH if depth else u.SceneCaptureSource.SCS_SCENE_COLOR_HDR_NO_ALPHA)
        self.capture.set_editor_property('max_view_distance_override',
            DEPTH_FAR_CM if depth else self.capture_height+2000.)
        if depth and 'near_override' not in self.report['depth']:
            # The native orthographic fallback is zero. Only touch the explicit
            # properties if this Python build exposes both of them.
            near_names = ('custom_near_clipping_plane', 'override_custom_near_clipping_plane')
            if all(hasattr(self.capture, name) for name in near_names):
                self.capture.set_editor_property(near_names[0], 0.)
                self.capture.set_editor_property(near_names[1], True)
                self.report['depth']['near_override'] = 'explicit_zero'
            else:
                self.report['depth']['near_override'] = 'native_orthographic_default_zero'
        # A clear/depth miss is far, never zero (= the capture plane). The
        # conversion produces negative height outside the scene; runtime masks
        # height <=-1000 rather than treating the miss as a foreground surface.
        clear = u.LinearColor(DEPTH_FAR_CM, 0., 0., 0.) if depth else u.LinearColor(0., 0., 0., 1.)
        u.RenderingLibrary.clear_render_target2d(self.world, target, clear)
        self.capture.capture_scene()

    def _convert_height(self):
        u.RenderingLibrary.clear_render_target2d(self.world, self.height_rt,
            u.LinearColor(self.capture_z-DEPTH_FAR_CM, 0., 0., 0.))
        u.RenderingLibrary.draw_material_to_render_target(self.world, self.height_rt, self.depth_mid)

    def _store_layer(self, tile, layer):
        path = self._path(tile, layer)
        compression = self.depth_compression if layer == 'depth' else self.compression
        filtering = u.TextureFilter.TF_NEAREST if layer == 'depth' else u.TextureFilter.TF_TRILINEAR
        target = self.height_rt if layer == 'depth' else self.rt
        texture = self._find_texture(path)
        if texture is not None:
            assert self.overwrite, path
            u.RenderingLibrary.convert_render_target_to_texture2d_editor_only(self.world, target, texture)
        else:
            texture = u.RenderingLibrary.render_target_create_static_texture2d_editor_only(
                target, path, compression, u.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
        assert texture and texture.get_path_name().split('.')[0] == path, ('Unexpected output asset', path)
        for key, value in {'srgb': False, 'compression_settings': compression,
                           'mip_gen_settings': u.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE,
                           'address_x': u.TextureAddress.TA_CLAMP, 'address_y': u.TextureAddress.TA_CLAMP,
                           'filter': filtering, 'lod_bias': 0,
                           'never_stream': True}.items():
            if texture.get_editor_property(key) != value:
                texture.set_editor_property(key, value)
        self.pending_metadata[path] = json.dumps({
            'index': tile['index'], 'layer': layer, 'bounds': tile['bounds'],
            'texel_cm': self.texel_cm, 'capture_center_xy': tile['capture_center_xy'],
            'capture_z': self.capture_z,
            'encoding': 'world_height_cm' if layer == 'depth' else 'linear_scene_colour'})
        tile[layer] = path
        # Hold strong Python references until finalization after EndPIE. Do not
        # call any EditorAssetLibrary operation while this world is playing.
        self.textures.append(texture)
        self.report['textures'][path] = {'size': [int(texture.blueprint_get_size_x()), int(texture.blueprint_get_size_y())],
                                         'mips_expected': self.report['mips_expected'], 'mips_actual': None,
                                         'layer': layer, 'compression': str(compression),
                                         'filter': str(filtering), 'sample_mip': 0 if layer == 'depth' else 'automatic',
                                         'saved': False, 'capture_metadata': self.pending_metadata[path]}

    def _generate(self):
        yield  # Finish registration before the first explicit capture.
        for tile in self.tiles:
            for layer in LAYERS:
                self.report.update(stage='capture', current_tile=tile['index'], current_layer=layer)
                self._capture_layer(tile, layer)
                yield  # Let the queued render finish before readback/asset conversion.
                if layer == 'depth':
                    self.report['stage'] = 'convert_world_height'
                    self._convert_height()
                    yield  # Complete the GPU subtraction before reading height RT.
                self.report['stage'] = 'store_unsaved_texture'
                self._store_layer(tile, layer)
                self._write()
                yield
            tile['mips_expected'] = self.report['mips_expected']
            tile['mips_actual'] = None
            tile['capture_z'] = self.capture_z
            self.report['tiles'].append(dict(tile))
            self._write()
        self.report['stage'] = 'verify'
        self._write()
        # Flush compilation once, after all textures. This does not change any
        # renderer cvar or the input components; it completes queued DDC builds.
        u.SystemLibrary.execute_console_command(self.world, 'Editor.AsyncTextureCompilationFinishAll')
        resource_deadline = time.monotonic()+120.
        repair_after = time.monotonic()+5.
        repaired = set()
        last_report = 0.
        while True:
            pending = []
            for texture in self.textures:
                path = texture.get_path_name().split('.')[0]
                row = self.report['textures'][path]
                # Compilation may finish before the game/render-thread resource
                # hand-off. Wait for actual dimensions/residency; one tick is not
                # a completion guarantee and may still expose a 32px placeholder.
                row['size'] = [int(texture.blueprint_get_size_x()), int(texture.blueprint_get_size_y())]
                assert texture.get_editor_property('srgb') is False, path
                row['resident_bytes'] = int(texture.blueprint_get_memory_size())
                if row['size'] != [self.texture_size]*2 or row['resident_bytes'] <= 0:
                    pending.append(path)
            self.report['pending_resources'] = pending
            if not pending:
                break
            now = time.monotonic()
            assert now < resource_deadline, ('Texture resources did not become ready', pending)
            # UE 5.8 occasionally leaves a completed half/BC6 build without a
            # platform resource. One lossless-format rebuild repaired this in
            # the validated bake; do not loop or reduce image precision.
            if now >= repair_after:
                for texture in self.textures:
                    path = texture.get_path_name().split('.')[0]
                    if path not in pending or path in repaired:
                        continue
                    repaired.add(path)
                    fallback = (u.TextureCompressionSettings.TC_SINGLE_FLOAT if path.endswith('_depth')
                                else u.TextureCompressionSettings.TC_HDR)
                    if texture.get_editor_property('compression_settings') != fallback:
                        texture.set_editor_property('compression_settings', fallback)
                        self.report.setdefault('resource_format_rebuilds', []).append(path)
            if now-last_report >= 1.:
                self._write()
                last_report = now
            yield
        self.report['resources_verified'] = True
        self.report.update(success=False, stage='captured', capture_complete=True,
                           next_step='End PIE, then call finalize_assets().')

    def _write(self):
        self.out.parent.mkdir(parents=True, exist_ok=True)
        temporary = self.out.with_suffix('.json.tmp')
        temporary.write_text(json.dumps(self.report, ensure_ascii=False, indent=2), encoding='utf-8')
        temporary.replace(self.out)

    def tick(self, delta_seconds):
        if self.finished:
            return
        try:
            assert time.monotonic() < self.deadline, 'Capture job exceeded its deadline.'
            assert u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world() == self.world, 'PIE ended during capture.'
            next(self.generator)
        except StopIteration:
            self.finish()
        except Exception:
            self.report.update(success=False, stage='failed', error=traceback.format_exc())
            self.finish()

    def finish(self):
        if self.finished:
            return
        self.finished = True
        # The handle belongs to this object. Remove it before any fallible
        # cleanup, so neither StopIteration nor cleanup errors can loop per frame.
        if self.handle is not None:
            handle, self.handle = self.handle, None
            try:
                u.unregister_slate_post_tick_callback(handle)
                self.callback_removed = True
            except Exception:
                self.report['cleanup_errors'].append(traceback.format_exc())
        else:
            self.callback_removed = True
        for action in (
            lambda: self.capture.set_editor_property('texture_target', None) if self.capture else None,
            lambda: self.actor.destroy_actor() if self.actor else None,
            lambda: u.RenderingLibrary.release_render_target2d(self.rt) if self.rt else None,
            lambda: u.RenderingLibrary.release_render_target2d(self.depth_rt) if self.depth_rt else None,
            lambda: u.RenderingLibrary.release_render_target2d(self.height_rt) if self.height_rt else None,
        ):
            try:
                action()
            except Exception:
                self.report['cleanup_errors'].append(traceback.format_exc())
        self.capture = self.actor = self.rt = None
        self.depth_mid = self.depth_rt = self.height_rt = None
        # Input components are caller-owned. Drop our world references so EndPIE
        # can cleanly destroy that world; only the generated textures survive.
        self.ground = self.structure = self.combined = []
        self.world = None
        self.report.update(callback_removed=self.callback_removed,
                           elapsed_seconds=round(time.monotonic()-self.started, 3))
        if self.report['cleanup_errors']:
            self.report['success'] = False
        self._write()
        u.log('Plan basemap '+self.report['stage']+': '+str(self.out))

    def stop(self):
        if not self.finished:
            self.report.update(success=False, stage='stopped')
            self.finish()

    def finalize_assets(self):
        """Save the captured textures after PIE; safe to retry a partial save."""
        assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(), 'End PIE before finalizing texture assets.'
        assert self.finished and self.report['capture_complete'], 'Capture has not completed successfully.'
        assert not self.report['cleanup_errors'], 'Resolve capture cleanup errors before finalization.'
        assert len(self.textures) == len(self.tiles)*len(LAYERS), 'Incomplete colour/depth tile capture.'
        if self.report['finalized']:
            return self.report
        self.report.update(stage='finalizing', success=False)
        self._write()
        try:
            lib = u.EditorAssetLibrary
            for texture in self.textures:
                path = texture.get_path_name().split('.')[0]
                assert path in self.pending_metadata and isinstance(texture, u.Texture2D), path
                lib.set_metadata_tag(texture, 'GHS.PlanBasemap.Owner', OWNER)
                lib.set_metadata_tag(texture, 'GHS.PlanBasemap.Capture', self.pending_metadata[path])
                assert lib.save_loaded_asset(texture, only_if_is_dirty=False), path
                disk = self._disk_path(path)
                assert disk.is_file() and disk.stat().st_size > 0, ('Texture file was not written', path)
                row = self.report['textures'][path]
                row.update(saved=True, file_bytes=disk.stat().st_size,
                           resident_bytes=int(texture.blueprint_get_memory_size()),
                           compression_actual=str(texture.get_editor_property('compression_settings')))
                assert row['resident_bytes'] > 0, ('Saved texture has no platform data', path)
                self._write()
            self.report.pop('finalize_error', None)
            self.report.pop('next_step', None)
            self.report.update(success=True, finalized=True, stage='complete')
            self._write()
        except Exception:
            self.report.update(success=False, stage='finalize_failed', finalize_error=traceback.format_exc())
            self._write()
            raise
        return self.report


def start(world, ground_components, static_components, bounds, floor_z,
          texel_cm=2., texture_size=2048, gutter=64, capture_height=3000.,
          asset_root=ASSET_ROOT, manifest_path=None, overwrite=False,
          only_first_tile=False, compression=None, depth_compression=None):
    """Start an asynchronous bake; returns a job with .report, .out and .stop().

    Bounds are [xmin,ymin,xmax,ymax] in world centimetres. floor_z is the future
    display-plane height; capture_height must clear the tallest supplied mesh.
    Existing output paths require explicit overwrite=True. Input components must
    remain alive/unchanged until captured. After that, end PIE and finalize_assets.
    """
    global _run
    assert _run is None or _run.finished, 'A basemap bake is running; stop it explicitly first.'
    assert _run is None or not _run.report.get('capture_complete') or _run.report.get('finalized'), 'Finalize the previous captured textures before starting another job.'
    _run = Bake(world, ground_components, static_components, bounds, floor_z,
                texel_cm, texture_size, gutter, capture_height, asset_root,
                manifest_path, overwrite, only_first_tile,
                compression or u.TextureCompressionSettings.TC_HDR_COMPRESSED,
                depth_compression or u.TextureCompressionSettings.TC_HALF_FLOAT)
    return _run


def smoke(world, ground_components, static_components, bounds, floor_z, **kwargs):
    """Bake only the first tile into a separate folder for colour/UV validation."""
    kwargs.setdefault('only_first_tile', True)
    kwargs.setdefault('asset_root', ASSET_ROOT.rsplit('/', 1)[0]+'/Smoke/Textures')
    root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    kwargs.setdefault('manifest_path', root/'Saved/GHSPlanBasemap/smoke.json')
    return start(world, ground_components, static_components, bounds, floor_z, **kwargs)


def stop():
    if _run is not None:
        _run.stop()


def finalize_assets(job=None):
    """After ending PIE, save a completed capture; defaults to the current job."""
    job = job if job is not None else _run
    assert job is not None, 'There is no captured basemap job to finalize.'
    return job.finalize_assets()
