"""Toggle the isolated pallet experiment in PIE without writing the level.

start() leaves the experiment visible. toggle(False) restores original meshes
and materials. stop() restores and removes the parameter-sync callback.
Ending PIE discards all replacements. No configuration or map is saved.
"""
import time
import unreal as u

PREFIX = '/Game/GHSZcoolSmartFactory/PalletMipTrial'
_session = None


class Preview:
    def __init__(self):
        self.world = u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()
        assert self.world, 'Start PIE before enabling the trial.'
        self.mesh = u.load_asset(PREFIX+'/Meshes/SM_GHS_Presentation_CargoMid')
        assert self.mesh
        self.rows = []
        for actor in u.GameplayStatics.get_all_actors_of_class(self.world,u.Actor):
            if actor.get_actor_label() != 'GHS_CAD_PalletCargo':
                continue
            for component in actor.get_components_by_class(u.InstancedStaticMeshComponent):
                assert component.static_mesh.get_path_name().startswith(
                    '/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoMid.')
                original = component.get_material(0)
                assert isinstance(original,u.MaterialInstanceDynamic), 'Wait for GHS inventory initialization.'
                parent = original.get_editor_property('parent')
                assert parent.get_path_name().split('.')[0] in (
                    '/Game/GHSZcoolSmartFactory/CAD24/Materials/M_Capacity_Floor_M_Zcool_Cobalt',
                    '/Game/GHSZcoolSmartFactory/CAD24/Materials/M_Inventory_Floor_M_Zcool_Cobalt'
                ), 'Trial is only for the initialized GHS CAD24 ground group.'
                variant = 'Inventory' if 'Inventory' in parent.get_name() else 'Capacity'
                material = u.load_asset(PREFIX+'/Materials/M_PalletMip_'+variant)
                dynamic = u.MaterialLibrary.create_dynamic_material_instance(self.world,material)
                dynamic.copy_material_instance_parameters(original,True)
                self.rows.append(dict(component=component,mesh=component.static_mesh,
                    original=original,trial=dynamic,count=component.get_instance_count(),capacity=None))
        assert self.rows, 'The GHS ground pallet group is not ready.'
        self.enabled = False
        self.last_sync = 0.
        self.handle = u.register_slate_post_tick_callback(self.tick)

    def toggle(self,enabled):
        for row in self.rows:
            component=row['component']
            target=self.mesh if enabled else row['mesh']
            mobility=component.get_editor_property('mobility')
            if component.static_mesh!=target:
                try:
                    component.set_mobility(u.ComponentMobility.MOVABLE)
                    assert component.set_static_mesh(target)
                finally:
                    component.set_mobility(mobility)
            component.set_material(0,row['trial'] if enabled else row['original'])
            assert component.static_mesh==target
            assert component.get_instance_count()==row['count']
        self.enabled=bool(enabled)

    def tick(self,delta):
        if u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()!=self.world:
            u.unregister_slate_post_tick_callback(self.handle)
            self.handle=None
            return
        if any(not u.SystemLibrary.is_valid(row['component']) or
               (self.enabled and (row['component'].static_mesh!=self.mesh or
                row['component'].get_material(0)!=row['trial'])) for row in self.rows):
            # Leaving a warehouse can unload/reinitialize actors inside the same
            # UWorld. Do not overwrite materials now owned by that transition.
            self.stop()
            return
        if not self.enabled or time.monotonic()-self.last_sync<.25:
            return
        self.last_sync=time.monotonic()
        # StorageCapacity owns the original MID. Keep its slider values in sync;
        # inventory bit fields remain on the unchanged instanced component.
        for row in self.rows:
            value=row['original'].get_scalar_parameter_value('StorageCapacity')
            if value!=row['capacity']:
                row['trial'].set_scalar_parameter_value('StorageCapacity',value)
                row['capacity']=value

    def stop(self):
        if self.enabled and u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()==self.world:
            for row in self.rows:
                component=row['component']
                if not u.SystemLibrary.is_valid(component):
                    continue
                if component.static_mesh==self.mesh:
                    mobility=component.get_editor_property('mobility')
                    try:
                        component.set_mobility(u.ComponentMobility.MOVABLE)
                        component.set_static_mesh(row['mesh'])
                    finally:
                        component.set_mobility(mobility)
                if component.get_material(0)==row['trial']:
                    component.set_material(0,row['original'])
            self.enabled=False
        if self.handle is not None:
            u.unregister_slate_post_tick_callback(self.handle)
            self.handle=None


def start():
    global _session
    stop()
    _session=Preview()
    _session.toggle(True)
    return _session


def toggle(enabled):
    assert _session
    _session.toggle(enabled)


def stop():
    global _session
    if _session:
        _session.stop()
        _session=None
