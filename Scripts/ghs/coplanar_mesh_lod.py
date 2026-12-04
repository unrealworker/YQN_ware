"""Remove coincident area from the actual rendered LODs, retaining material and UV data."""
from collections import Counter
from math import sqrt

import unreal as u

from coplanar_faces import trim_overlaps


query = u.GeometryScript_MeshQueries
edits = u.GeometryScript_MeshEdits
materials = u.GeometryScript_Materials


def xyz(vector):
    return vector.x, vector.y, vector.z


def interpolate(corners, weights):
    return tuple(sum(weight * value for weight, value in zip(weights, component))
                 for component in zip(*corners))


def normalized(values):
    length = sqrt(sum(a * a for a in values))
    return tuple(a / length for a in values) if length else values


def read_lod(mesh, level):
    dynamic = u.DynamicMesh()
    _, outcome = u.GeometryScript_AssetUtils.copy_mesh_from_static_mesh_v2(
        mesh, dynamic, u.GeometryScriptCopyMeshFromAssetOptions(),
        u.GeometryScriptMeshReadLOD(lod_type=u.GeometryScriptLODType.RENDER_DATA, lod_index=level),
        use_section_materials=False)
    assert outcome == u.GeometryScriptOutcomePins.SUCCESS
    return dynamic


def analysis(dynamic, priority):
    triangles, labels = [], []
    has_uv1 = query.get_num_uv_sets(dynamic) > 1
    for index in range(dynamic.get_triangle_count()):
        valid, *positions = query.get_triangle_positions(dynamic, index)
        role, has_role = materials.get_triangle_material_id(dynamic, index)
        assert valid and has_role
        triangles.append(tuple(map(xyz, positions)))
        slot = query.get_triangle_u_vs(dynamic, 1, index)[0].x if has_uv1 else None
        labels.append((role, slot))
    pairs, replacements = trim_overlaps(triangles, [priority(*label) for label in labels])
    return triangles, labels, pairs, replacements


def replace_triangles(dynamic, triangles, labels, replacements):
    # Stock appearance comes from static material IDs and the inventory mask from UV1.
    # Near LODs also use split corner normals. Never flatten normals across a bevel.
    assert not query.get_has_vertex_colors(dynamic), 'Vertex-colour meshes need a separate colour transfer.'
    channels = query.get_num_uv_sets(dynamic)
    for index, pieces in replacements.items():
        if pieces:
            *normal_data, normals_valid = query.get_triangle_normals(dynamic, index)
            assert normals_valid
            normals = list(map(xyz, normal_data[-3:]))
            uvs = []
            for layer in range(channels):
                a, b, c, valid = query.get_triangle_u_vs(dynamic, layer, index)
                assert valid
                uvs.append([(uv.x, uv.y) for uv in (a,b,c)])
            for corners in pieces:
                vertices = [edits.add_vertex_to_mesh(
                    dynamic, interpolate(triangles[index], weights), True)[1] for weights in corners]
                _, face = edits.add_triangle_to_mesh(dynamic, vertices, 0, True)
                assert face >= 0
                _, valid = materials.set_triangle_material_id(dynamic, face, labels[index][0], True)
                assert valid
                facet = u.GeometryScriptTriangle(*(normalized(interpolate(normals, w)) for w in corners))
                _, valid = u.GeometryScript_Normals.set_mesh_triangle_normals(dynamic, face, facet, True)
                assert valid
                for layer, uv in enumerate(uvs):
                    facet_uv = u.GeometryScriptUVTriangle(*(interpolate(uv, w) for w in corners))
                    _, valid = u.GeometryScript_UVs.set_mesh_triangle_u_vs(dynamic, layer, face, facet_uv, True)
                    assert valid
        _, removed = edits.delete_triangle_from_mesh(dynamic, index, True)
        assert removed


def clean_mesh(mesh, priority, write=True):
    editor = u.get_editor_subsystem(u.StaticMeshEditorSubsystem)
    levels = range(mesh.get_num_lods())
    # Snapshot generated LODs before changing LOD0 (the editor rebuilds all dependants).
    snapshots = [read_lod(mesh, level) for level in levels]
    thresholds = list(editor.get_lod_screen_sizes(mesh))
    original_slots = [(str(s.material_slot_name), s.material_interface.get_path_name()) for s in mesh.static_materials]
    report = []
    for level, dynamic in enumerate(snapshots):
        triangles, labels, pairs, replacements = analysis(dynamic, priority)
        counts = Counter(str(tuple(sorted([labels[a][0], labels[b][0]]))) for a,b,_ in pairs)
        row = dict(level=level, triangles_before=len(triangles), before=len(pairs), material_pairs=dict(counts))
        report.append(row)
        if not write:
            continue
        reduction = editor.get_lod_reduction_settings(mesh, level)
        depended_on_edited_lod = reduction.base_lod_model < level and reduction.percent_triangles < 1.
        # A generated LOD retains the geometry actually shipped before the edit.
        if pairs or depended_on_edited_lod:
            replace_triangles(dynamic, triangles, labels, replacements)
            reduction.percent_triangles = reduction.percent_vertices = 1.
            reduction.base_lod_model = level
            opts = u.GeometryScriptCopyMeshToAssetOptions(
                enable_recompute_tangents=True,
                generate_lightmap_u_vs=u.GeometryScriptGenerateLightmapUVOptions.DO_NOT_GENERATE_LIGHTMAP_U_VS)
            _, outcome = u.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
                dynamic, mesh, opts, u.GeometryScriptMeshWriteLOD(lod_index=level), use_section_materials=False)
            assert outcome == u.GeometryScriptOutcomePins.SUCCESS
            editor.set_lod_reduction_settings(mesh, level, reduction)
    if write:
        assert original_slots == [(str(s.material_slot_name), s.material_interface.get_path_name()) for s in mesh.static_materials]
        if list(editor.get_lod_screen_sizes(mesh)) != thresholds:
            assert editor.set_lod_screen_sizes(mesh, thresholds)
        assert list(editor.get_lod_screen_sizes(mesh)) == thresholds
        for level, row in enumerate(report):
            triangles, _, pairs, _ = analysis(read_lod(mesh, level), priority)
            row.update(triangles_after=len(triangles), after=len(pairs))
            assert not pairs, (mesh.get_name(), level, len(pairs), pairs[:6])
    return report
