"""Build centered F20 shelf runs from the shipping carton's lowest authored LOD."""
import unreal as ue


FOLDER = "/Game/MPRWarehouse/Inventory/Runs"
SOURCE = "/Game/MPRWarehouse/Inventory/SM_MPR_F20_Carton"
PITCH_CM = 40.64


def rendered_lod(asset, index):
    result = ue.DynamicMesh()
    _, outcome = ue.GeometryScript_AssetUtils.copy_mesh_from_static_mesh_v2(
        asset, result, ue.GeometryScriptCopyMeshFromAssetOptions(),
        ue.GeometryScriptMeshReadLOD(lod_type=ue.GeometryScriptLODType.RENDER_DATA, lod_index=index),
        use_section_materials=False)
    assert outcome == ue.GeometryScriptOutcomePins.SUCCESS, asset.get_path_name()
    return result


def build():
    library = ue.EditorAssetLibrary
    source = library.load_asset(SOURCE)
    carton = rendered_lod(source, 2)
    assert carton.get_triangle_count() == 12
    material_ids = {ue.GeometryScript_Materials.get_triangle_material_id(carton, i)[0]
                    for i in range(carton.get_triangle_count())}
    assert len(material_ids) == 1
    cardboard = source.get_material(material_ids.pop())
    assert cardboard and "Cardboard" in cardboard.get_name()
    for face in range(carton.get_triangle_count()):
        ue.GeometryScript_Materials.set_triangle_material_id(carton, face, 0, True)
    library.make_directory(FOLDER)
    for count in range(1, 10):
        path = f"{FOLDER}/SM_MPR_F20_Run_{count}"
        combined = ue.DynamicMesh()
        for column in range(count):
            offset = (column - (count - 1) / 2) * PITCH_CM
            ue.GeometryScript_MeshEdits.append_mesh(combined, carton, ue.Transform(location=[offset, 0, 0]))
        if library.does_asset_exist(path):
            asset = library.load_asset(path)
            _, outcome = ue.GeometryScript_AssetUtils.copy_mesh_to_static_mesh(
                combined, asset, ue.GeometryScriptCopyMeshToAssetOptions(),
                ue.GeometryScriptMeshWriteLOD(lod_index=0), use_section_materials=False)
        else:
            options = ue.GeometryScriptCreateNewStaticMeshAssetOptions(enable_collision=False)
            asset, outcome = ue.GeometryScript_NewAssetUtils.create_new_static_mesh_asset_from_mesh(
                combined, path, options)
        assert outcome == ue.GeometryScriptOutcomePins.SUCCESS, path
        asset.set_material(0, cardboard)
        assert library.save_loaded_asset(asset, only_if_is_dirty=False), path
        assert rendered_lod(asset, 0).get_triangle_count() == 12 * count
        assert len(asset.get_editor_property("static_materials")) == 1
        bounds = asset.get_bounding_box()
        half_width = (35.56 + (count - 1) * PITCH_CM) / 2
        for corner, sign in [(bounds.min, -1), (bounds.max, 1)]:
            for actual, expected in zip((corner.x, corner.y, corner.z), (half_width, 26.67, 17.145)):
                assert abs(actual - sign * expected) < 0.02, (path, actual, expected)
    ue.log("MPR_F20_RUN_ASSETS_COMPLETE")


if __name__ == "__main__":
    build()
