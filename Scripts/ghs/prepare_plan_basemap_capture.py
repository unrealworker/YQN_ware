"""Select live warehouse floor and structures; temporarily hide cargo for baking."""
import json
from pathlib import Path
import unreal as u
import bake_plan_basemap as bake

_originals=[]
_pawn=None
_enabled=None
_method=None
_lods=[]

def restore():
    global _originals,_pawn,_lods
    for component,index,material in _originals:
        try:component.set_material(index,material)
        except Exception:pass  # PIE may already have been torn down.
    _originals=[]
    for component,lod in _lods:
        try:component.set_forced_lod_model(lod)
        except Exception:pass
    _lods=[]
    if _pawn:
        try:
            _pawn.set_plan_proxy_method(_method)
            _pawn.set_editor_property('enable_plan_proxy',_enabled)
        except Exception:pass
        _pawn=None

def start(smoke=True,overwrite=False):
    global _pawn,_enabled,_method
    assert not _originals,'Restore the previous capture inputs first.'
    w=u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world();assert w
    pc=u.GameplayStatics.get_player_controller(w,0);_pawn=pc.get_controlled_pawn()
    _enabled=_pawn.get_editor_property('enable_plan_proxy')
    _method=_pawn.get_editor_property('plan_proxy_method')
    # The method setter restores original mesh bindings synchronously. Merely
    # disabling the feature would leave proxy meshes until the following tick.
    _pawn.set_plan_proxy_method(0)
    _pawn.set_editor_property('enable_plan_proxy',False)
    root=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
    rows=json.loads((root/'Saved/GHSPlanBasemap/geometry.json').read_text())['meshes']
    wanted={r['source']:r for r in rows}
    hidden=u.load_asset('/Game/GHSZcoolSmartFactory/PlanBasemapTrial/Materials/M_BakeHidden');assert hidden
    ground=[];structure=[];bounds=[float('inf'),float('inf'),-float('inf'),-float('inf')]
    try:
        for a in u.GameplayStatics.get_all_actors_of_class(w,u.Actor):
            for c in a.get_components_by_class(u.StaticMeshComponent):
                m=c.static_mesh
                if not m:continue
                origin,extent,_=u.SystemLibrary.get_component_bounds(c)
                if c.is_visible() and not a.get_editor_property('hidden') and (m.get_name()=='SM_GHS_CAD_Floor' or (m.get_path_name()=='/Engine/BasicShapes/Cube.Cube' and extent.x>500 and extent.y>500 and 0<origin.z+extent.z<2)):
                    ground.append(c)
                row=wanted.get(m.get_path_name().split('.')[0])
                if not row:continue
                structure.append(c)
                # Match the LOD3 geometry used at the actual handoff scale.
                # Near LOD0 has narrower beams and would visibly lose blue.
                _lods.append((c,c.get_editor_property('forced_lod_model')))
                c.set_forced_lod_model(4)
                bounds=[min(bounds[0],origin.x-extent.x),min(bounds[1],origin.y-extent.y),max(bounds[2],origin.x+extent.x),max(bounds[3],origin.y+extent.y)]
                for i in row['keepOriginalSlots']:
                    _originals.append((c,i,c.get_material(i)));c.set_material(i,hidden)
        assert len(ground)==3 and len(structure)==34,(len(ground),len(structure))
        # The actual floor tops are 1.6 and 1.9 cm. A 2.1 cm image plane clears both.
        bounds=[bounds[0]-4,bounds[1]-4,bounds[2]+4,bounds[3]+4]
        return (bake.smoke if smoke else bake.start)(w,ground,structure,
            [-14000.,-4000.,-10160.,-160.] if smoke else bounds,2.1,overwrite=overwrite)
    except Exception:
        restore();raise
