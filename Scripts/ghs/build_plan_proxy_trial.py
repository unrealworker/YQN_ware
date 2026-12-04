"""Build isolated 2D storage proxies; import this module and explicitly call main().

No map, source mesh, material, instance or runtime state is modified. Simple
contains broad top surfaces. Blend retains the source render LOD3 and adds the
same surfaces. UV2.x identifies original (0) versus proxy (1) triangles; the
caller supplies the transition materials after this geometry-only build.
"""
from collections import Counter
import hashlib
import json
from pathlib import Path

import unreal as u

from coplanar_mesh_lod import read_lod


DEST = '/Game/GHSZcoolSmartFactory/PlanProxyTrial'
RACK_SOURCE = '/Game/GHSZcoolSmartFactory/Inventory/RackJoints'
FLOOR_SOURCE = '/Game/GHSZcoolSmartFactory/PalletMipTrial/Meshes/SM_GHS_Presentation_CargoMid'
VARIANTS = ('A', 'A_PASS', 'A1', 'B', 'B_PASS', 'C', 'C_PASS', 'D1')
OWNER = 'ghs-plan-proxy-trial-v1'


def file_hash(root, package):
    package = package.split('.')[0]
    assert package.startswith('/Game/'), package
    path = root / 'Content' / (package.removeprefix('/Game/') + '.uasset')
    return hashlib.sha256(path.read_bytes()).hexdigest()


def material_signature(mesh):
    return [(str(slot.material_slot_name),
             str(slot.get_editor_property('imported_material_slot_name')),
             slot.material_interface.get_path_name() if slot.material_interface else None)
            for slot in mesh.static_materials]


def collision_signature(mesh):
    body = mesh.get_editor_property('body_setup')
    return None if body is None else {
        'complexity': str(body.get_editor_property('collision_trace_flag')),
        'simple_shapes': body.get_editor_property('agg_geom').export_text(),
    }


def box_values(box):
    return [[getattr(point, axis) for axis in 'xyz'] for point in (box.min, box.max)]


def merge_points(bounds, points):
    if bounds is None:
        return [[min(p[i] for p in points) for i in range(3)],
                [max(p[i] for p in points) for i in range(3)]]
    for i in range(3):
        bounds[0][i] = min(bounds[0][i], *(p[i] for p in points))
        bounds[1][i] = max(bounds[1][i], *(p[i] for p in points))
    return bounds


def geometry_envelopes(dynamic):
    """Read real render vertices; catalog dimensions are not geometry authority."""
    query = u.GeometryScript_MeshQueries
    assert query.get_num_uv_sets(dynamic) >= 2
    groups, steel, bounds = {}, {}, None
    for face in range(dynamic.get_triangle_count()):
        valid, *positions = query.get_triangle_positions(dynamic, face)
        role, valid_role = u.GeometryScript_Materials.get_triangle_material_id(dynamic, face)
        a, b, c, valid_uv = query.get_triangle_u_vs(dynamic, 1, face)
        assert valid and valid_role and valid_uv
        assert max(abs(v.x-round(a.x)) for v in (a, b, c)) < 1.e-4
        slot = int(round(a.x))
        points = [(p.x, p.y, p.z) for p in positions]
        bounds = merge_points(bounds, points)
        key = (role, slot)
        groups[key] = merge_points(groups.get(key), points)
        if role < 3:
            assert slot == -1
            axis, color = (1, 'blue') if role == 1 else (0, 'white')
            low, high = min(p[axis] for p in points), max(p[axis] for p in points)
            assert high <= .001 or low >= -.001, ('Unexpected steel spanning the center', role, points)
            side = -1 if high <= .001 else 1
            key = (color, side)
            steel[key] = merge_points(steel.get(key), points)
    return {'groups': groups, 'steel': steel, 'bounds': bounds}


def rack_quads(envelopes, storage):
    """Use each rendered slot's actual XY envelope/top Z; metadata only orders slots."""
    stacks, slots = storage['cargo_stacks'], storage['slots']
    assert len(stacks) == len(slots) and 0 < len(slots) <= 36
    quads = []

    def add(role, slot, bounds):
        low, high = bounds
        assert low[0] < high[0] and low[1] < high[1], (role, slot, bounds)
        quads.append((role, (float(slot), 0.),
                      (low[0], low[1], high[0], high[1]), high[2]))

    # Retain the source's two blue beam bands and only the white steel owned by
    # this body. Shared outer ends remain separate joint meshes. No full blue
    # backing or catalog-height frame is introduced.
    for (color, _side), bounds in sorted(envelopes['steel'].items()):
        add(1 if color == 'blue' else 0, -1, bounds)
    for index, (stack, slot) in enumerate(zip(stacks, slots)):
        assert (slot['index'], slot['level'], slot['column']) == (
            index, stack['level'], stack['column'])
        for role in (3, 4):
            assert (role, index) in envelopes['groups'], ('Missing rendered slot', role, index)
            add(role, index, envelopes['groups'][role, index])
    assert len(quads) == len(envelopes['steel']) + 2*len(slots)
    return quads


def floor_quads(reference):
    assert reference['name'] == 'SM_GHS_Presentation_CargoMid'
    bases = [float(z) * 100. for z in reference['pallet_base_z_m']]
    assert len(bases) == 2 and bases[0] == 0. and abs(bases[1]-98.80156) < .001
    half = bases[1]
    # Existing floor masks sample UV1: use its opaque point on every proxy face.
    solid = (.5, .05)
    return [quad for base in bases for quad in (
        (0, solid, (-60., -50., 60., 50.), base+16.4),
        (1, solid, (-58., -48., 58., 48.), base+half-.3),
    )]


def joint_quads(source):
    box = source.get_bounding_box()
    assert box.max.x > box.min.x and box.max.y > box.min.y
    return [(0, (-1., 0.), (box.min.x, box.min.y, box.max.x, box.max.y), box.max.z)]


def append_proxy(dynamic, quads):
    """Append authored +Z normals and three UV channels without changing old faces."""
    before = dynamic.get_triangle_count()
    grouped = {}
    for role, slot_uv, (x0, y0, x1, y1), z in quads:
        points = [(x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z)]
        texture = [(0., 0.), (1., 0.), (1., 1.), (0., 1.)]
        # Match the source UE render mesh's clockwise top-face winding.
        for corners in ((0, 2, 1), (0, 3, 2)):
            grouped.setdefault(role, []).extend(
                (points[i], texture[i], slot_uv) for i in corners)
    for role, corners in sorted(grouped.items()):
        buffers = u.GeometryScriptSimpleMeshBuffers(
            vertices=[corner[0] for corner in corners],
            normals=[(0., 0., 1.)] * len(corners),
            triangles=[(i, i+1, i+2) for i in range(0, len(corners), 3)])
        for channel, values in enumerate((
                [corner[1] for corner in corners],
                [corner[2] for corner in corners],
                [(1., 0.)] * len(corners))):
            buffers.set_editor_property('uv'+str(channel), values)
        dynamic.append_buffers_to_mesh(buffers, role, True)
    assert dynamic.get_triangle_count() == before + 2*len(quads)


def mark_original(dynamic):
    assert u.GeometryScript_MeshQueries.get_num_uv_sets(dynamic) == 2, 'Review existing UV2 before replacing it.'
    u.GeometryScript_UVs.set_num_uv_sets(dynamic, 3)
    zero = u.GeometryScriptUVTriangle((0., 0.), (0., 0.), (0., 0.))
    for face in range(dynamic.get_triangle_count()):
        _, valid = u.GeometryScript_UVs.set_mesh_triangle_u_vs(dynamic, 2, face, zero, True)
        assert valid


def validate_geometry(dynamic, kind, slot_count, originals, quads, materials):
    query = u.GeometryScript_MeshQueries
    proxy_triangles = 2*len(quads)
    assert query.get_num_uv_sets(dynamic) == 3
    assert dynamic.get_triangle_count() == originals + proxy_triangles
    markers, roles, slots = Counter(), Counter(), {}
    for face in range(dynamic.get_triangle_count()):
        role, valid = u.GeometryScript_Materials.get_triangle_material_id(dynamic, face)
        assert valid and 0 <= role < materials
        a, b, c, valid = query.get_triangle_u_vs(dynamic, 2, face)
        assert valid and a.x == b.x == c.x and a.y == b.y == c.y == 0.
        assert a.x in (0., 1.)
        marker = int(a.x)
        markers[marker] += 1
        if marker == 0:
            continue
        roles[role] += 1
        a, b, c, valid = query.get_triangle_u_vs(dynamic, 1, face)
        assert valid and a.x == b.x == c.x and a.y == b.y == c.y
        if kind == 'rack':
            assert a.x == round(a.x) and a.y == 0.
            slot = int(a.x)
            assert (slot == -1) == (role < 3)
            if slot >= 0:
                slots.setdefault(slot, set()).add(role)
        elif kind == 'floor':
            assert abs(a.x-.5) < 1.e-5 and abs(a.y-.05) < 1.e-4
        else:
            assert kind == 'joint' and role == 0 and a.x == -1. and a.y == 0.
        *normals, valid = query.get_triangle_normals(dynamic, face)
        assert valid
        assert all(abs(n.x) < 1.e-4 and abs(n.y) < 1.e-4 and n.z > .9999
                   for n in normals[-3:])
    assert markers[0] == originals and markers[1] == proxy_triangles
    if kind == 'rack':
        assert set(slots) == set(range(slot_count))
        assert all(value == {3, 4} for value in slots.values())
        assert roles == Counter(role for role, *_ in quads for _ in range(2))
    elif kind == 'floor':
        assert roles == {0: 4, 1: 4}
    else:
        assert roles == {0: 2}
    return {'triangles': dynamic.get_triangle_count(), 'original_triangles': originals,
            'proxy_triangles': proxy_triangles, 'proxy_roles': dict(roles)}


def destination(source, path, source_hash):
    library = u.EditorAssetLibrary
    if library.does_asset_exist(path):
        target = library.load_asset(path)
        assert library.get_metadata_tag(target, 'GHS.PlanProxy.Owner') == OWNER, path
        assert library.get_metadata_tag(target, 'GHS.PlanProxy.Source') == source.get_path_name().split('.')[0], path
        assert library.get_metadata_tag(target, 'GHS.PlanProxy.SourceHash') == source_hash, 'Source changed; review before rebuilding '+path
    else:
        target = library.duplicate_asset(source.get_path_name().split('.')[0], path)
        assert target
        library.set_metadata_tag(target, 'GHS.PlanProxy.Owner', OWNER)
        library.set_metadata_tag(target, 'GHS.PlanProxy.Source', source.get_path_name().split('.')[0])
        library.set_metadata_tag(target, 'GHS.PlanProxy.SourceHash', source_hash)
    assert target.get_name() == source.get_name()
    target.set_editor_property('static_materials', list(source.static_materials))
    return target


def preserve_collision_and_bounds(target, source):
    collision_source = source.get_editor_property('complex_collision_mesh') or source
    target.set_editor_property('complex_collision_mesh', collision_source)
    target.set_editor_property('lod_for_collision', source.get_editor_property('lod_for_collision'))
    assert collision_signature(target) == collision_signature(source)
    target.set_editor_property('positive_bounds_extension', (0., 0., 0.))
    target.set_editor_property('negative_bounds_extension', (0., 0., 0.))
    expected, actual = source.get_bounding_box(), target.get_bounding_box()
    extensions = {}
    for name, difference in (
            ('positive_bounds_extension', expected.max-actual.max),
            ('negative_bounds_extension', actual.min-expected.min)):
        # Some source LOD3 steel already exceeds the source's reported LOD0
        # bounds. Signed extensions preserve that exact existing ObjectBounds
        # contract for the floor mask and the transition's source geometry.
        extensions[name] = tuple(getattr(difference, axis) for axis in 'xyz')
        target.set_editor_property(name, extensions[name])
    actual = target.get_bounding_box()
    error = max(abs(a-b) for old, new in zip(box_values(expected), box_values(actual))
                for a, b in zip(old, new))
    assert error < .01, (target.get_name(), error)
    return {'source': box_values(expected), 'proxy': box_values(actual),
            'max_error_cm': error, 'extensions_cm': extensions,
            'complex_collision_source': collision_source.get_path_name()}


def write_asset(root, source, source_hash, mode, dynamic, kind, slot_count, originals, quads):
    editor = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    target = destination(source, DEST+'/'+mode+'/Meshes/'+source.get_name(), source_hash)
    signature = material_signature(source)
    assert source.get_num_lods() == 4
    if target.get_num_lods() > 1:
        assert editor.remove_lods(target)
    assert target.get_num_lods() == 1
    options = u.GeometryScriptCopyMeshToAssetOptions(
        enable_recompute_normals=False, enable_recompute_tangents=True,
        replace_materials=False, clean_assigned_materials=False,
        generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
    for level in range(target.get_num_lods()):
        _, outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
            dynamic, target, options, u.GeometryScriptMeshWriteLOD(lod_index=level),
            use_section_materials=False)
        assert outcome == u.GeometryScriptOutcomePins.SUCCESS
        reduction = editor.get_lod_reduction_settings(target, level)
        reduction.percent_triangles = reduction.percent_vertices = 1.
        reduction.base_lod_model = level
        editor.set_lod_reduction_settings(target, level, reduction)
        build = editor.get_lod_build_settings(target, level)
        build.recompute_normals = False
        build.use_full_precision_u_vs = True
        build.generate_lightmap_u_vs = False
        editor.set_lod_build_settings(target, level, build)
    assert editor.set_lod_screen_sizes(target, [1.])
    target.set_editor_property('allow_cpu_access', True)
    bounds = preserve_collision_and_bounds(target, source)
    assert material_signature(target) == signature
    checks = [validate_geometry(read_lod(target, level), kind, slot_count,
                                originals, quads, len(signature))
              for level in range(target.get_num_lods())]
    assert all(check == checks[0] for check in checks)
    assert u.EditorAssetLibrary.save_loaded_asset(target, only_if_is_dirty=False)
    assert file_hash(root, source.get_path_name()) == source_hash
    return target.get_path_name().split('.')[0], {'geometry': checks[0], 'bounds': bounds}


def main():
    """Build storage and shared-joint mesh pairs, without an automatic entrypoint."""
    assert not u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world(), 'End PIE before building proxies.'
    root = Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    storage = json.loads((root/'Content/GHSTwinUI/data/storage-capacity.json').read_bytes())
    floor = json.loads((root/'SourceAssets/GHS/DoublePallet/double_pallet_storage.json').read_bytes())
    joints = json.loads((root/'Content/GHSTwinUI/data/ghs-rack-joints.json').read_bytes())
    definitions = {row['name']: row for row in storage['meshes']}
    jobs = []
    for variant in VARIANTS:
        name = 'SM_GHS_V2Rack_CAD24_'+variant+'_Capacity'
        definition = definitions[name]
        jobs.append({'source': RACK_SOURCE+'/'+name, 'kind': 'rack', 'variant': variant,
                     'slots': len(definition['slots']), 'definition': definition, 'quads': None})
    reference = next(row for row in floor['meshes'] if row['name'] == FLOOR_SOURCE.rsplit('/', 1)[1])
    jobs.append({'source': FLOOR_SOURCE, 'kind': 'floor', 'variant': None,
                 'slots': 1, 'quads': floor_quads(reference)})
    assert len(jobs) == 9
    for joint in joints['joints']:
        jobs.append({'source': joints['root'].rstrip('/')+'/'+joint['mesh'],
                     'kind': 'joint', 'variant': None, 'slots': 0, 'quads': None})
    assert len({job['source'] for job in jobs}) == len(jobs)
    hashes = {job['source']: file_hash(root, job['source']) for job in jobs}
    dirty = {package.get_path_name() for package in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()}
    assert not set(hashes).intersection(dirty), 'Save/review dirty source meshes before building proxies.'
    rows = []
    for job in jobs:
        source = u.load_asset(job['source'])
        assert isinstance(source, u.StaticMesh) and source.get_num_lods() == 4
        signature = material_signature(source)
        assert len(signature) == (3 if job['kind'] == 'floor' else 7)
        blend = read_lod(source, 3)
        originals = blend.get_triangle_count()
        fallback = []
        render_bounds = None
        if job['kind'] == 'rack':
            envelopes = geometry_envelopes(blend)
            missing = [(role, index) for index in range(job['slots']) for role in (3, 4)
                       if (role, index) not in envelopes['groups']]
            if missing:
                near = geometry_envelopes(read_lod(source, 0))
                for key in missing:
                    assert key in near['groups'], ('Slot missing in both source LOD0 and LOD3', source.get_name(), key)
                    envelopes['groups'][key] = near['groups'][key]
                    envelopes['bounds'] = merge_points(envelopes['bounds'], near['groups'][key])
                    fallback.append(list(key))
            job['quads'] = rack_quads(envelopes, job['definition'])
            render_bounds = envelopes['bounds']
            for _role, _uv, (x0, y0, x1, y1), z in job['quads']:
                for point in ((x0, y0, z), (x1, y1, z)):
                    assert all(render_bounds[0][axis]-.001 <= point[axis] <= render_bounds[1][axis]+.001
                               for axis in range(3)), (source.get_name(), point, render_bounds)
        if job['kind'] == 'joint':
            job['quads'] = joint_quads(source)
        simple = u.DynamicMesh()
        append_proxy(simple, job['quads'])
        mark_original(blend)
        append_proxy(blend, job['quads'])
        row = {'source': job['source'], 'source_sha256': hashes[job['source']],
               'kind': job['kind'], 'variant': job['variant'], 'slot_count': job['slots'],
               'requiresInventory': job['kind'] != 'joint',
               'slot_fallback_from_lod0': fallback, 'source_render_bounds': render_bounds,
               'material_slots': signature, 'validation': {}}
        for mode, dynamic, count in (('Simple', simple, 0), ('Blend', blend, originals)):
            path, check = write_asset(root, source, hashes[job['source']], mode, dynamic,
                                      job['kind'], job['slots'], count, job['quads'])
            row[mode.lower()] = path
            row['validation'][mode.lower()] = check
        assert material_signature(source) == signature
        rows.append(row)
        u.log('PLAN_PROXY_BUILT '+source.get_name())
    assert all(file_hash(root, path) == before for path, before in hashes.items())
    output = root/'Saved/GHSPlanProxy/meshes.json'
    output.parent.mkdir(parents=True, exist_ok=True)
    result = {'owner': OWNER, 'source_lod': 3, 'output_lod_count': 1, 'marker_channel': 2,
              'original_marker': 0, 'proxy_marker': 1, 'rows': rows}
    output.write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf8')
    u.log('PLAN_PROXY_MESHES_OK '+str(output))
    return result
