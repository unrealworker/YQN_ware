"""Exact plan movements and four pallet additions from the 1120 source CAD."""
from pathlib import Path
import json,math
import prepare_cad1120_operations as cad

ROOT=Path(__file__).resolve().parents[2]
SOURCE=Path('D:/Data/仓库数据/MPR/平面布局图_MPR规划图V1.1_ALL-IN-ONE_1120.dxf')

def main():
    doc=cad.dxf(SOURCE)
    by_id={e['handle']:e for e in doc['entities']}
    def geometry(h):
        points=[]
        def walk(r,m):
            if cad.value(r,0)=='INSERT':
                b=doc['blocks'][cad.value(r,2)];m=cad.insert(r,b,m)
                for c in b['records']:walk(c,m)
            elif cad.value(r,0)=='LINE':
                for k in (10,11):points.append(cad.local(m,(float(cad.value(r,k)),float(cad.value(r,k+10)))))
            elif cad.value(r,0)=='LWPOLYLINE':
                xs=[float(v) for k,v in r if k==10];ys=[float(v) for k,v in r if k==20]
                points.extend(cad.local(m,p) for p in zip(xs,ys))
        walk(by_id[h]['records'][0],cad.IDENTITY)
        b=cad.bounds(points)
        return dict(center_m=[(b[0]+b[2])/2,(b[1]+b[3])/2],bounds_m=b)
    layout=cad.read(ROOT/'SourceAssets/MPR/mpr_cad_layout.json')
    pallet_ids=['2D4E10','2D4E17','2D4E1E','2D4E25','2D4E2C']
    pallets=[]
    for h in pallet_ids:
        old=next(x for x in layout['pallet_positions'] if x['source_handles']==[h])
        new=geometry(h)
        assert abs(new['center_m'][0]-old['position_m'][0]+3.9624)<.00002
        assert abs(new['center_m'][1]-old['position_m'][1])<.00002
        pallets.append(dict(source_handle=h,before_center_m=old['position_m'],after_geometry=new))
    audit=cad.read(ROOT/'SourceAssets/MPR/conveyor_audit_20261107/patch_manifest.json')
    feed=next(x['add'] for x in audit['replace'] if x['source_handle']=='2E7F10')
    new=geometry('2E7F10')
    assert math.dist(new['center_m'],[-111.13085,9.33676])<.0001
    result=dict(source_dxf=str(SOURCE),source_sha256=doc['sha256'],
        connected_intake=dict(source_handle='2D457E',mesh_name='SM_MPR_CAD_2D457E_Connected',delta_cad_m=[-3.9624,0,0]),
        pallets=pallets,
        new_pallets=[dict(source_handle=h,geometry=geometry(h)) for h in ['3B09EB','3B09F3','3B09FB','3B0A03']],
        supply_belt=dict(source_handle='2E7F10',old_pose=feed,new_geometry=new,new_native_mesh_yaw_cad_deg=-90,
            basis='Existing CAD-native mesh has old plan orientation baked in. Rotate it by the INSERT angle delta 90-180=-90 degrees.'),
        preserve_runtime=['all central conveyors and manual load stations','7 retained operators','full-cart exchange state machine'])
    path=ROOT/'SourceAssets/MPR/cad_revision_1120/moves_patch.json'
    path.write_text(json.dumps(result,ensure_ascii=False,indent=2),encoding='utf8')
    print('CAD1120_MOVES_VALIDATED: intake, 5 moved pallets, 4 added pallets, supply belt')

if __name__=='__main__':main()
