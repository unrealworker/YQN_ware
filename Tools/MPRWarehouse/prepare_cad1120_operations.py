"""Derive the 1120 operations delta from physical CAD outlines and the repaired scene inventory."""
import argparse
import hashlib
import json
import math
from collections import Counter
from itertools import combinations
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'SourceAssets/MPR'
INCH = .0254
SF = '*U1907'
ROLLER = {'*U1897', '*U1898', '*U1899'}
TABLE = {'ASSETS_普通打包台', 'ASSETS_收货工作台'}
DWS = 'ASSETS_物流猫14格口DWS摆轮'
CONTAINERS = {'44308C','4430B5','4430DB','443101','443127','44314D','443173','443199','4431BF'}
SOURCE_SHA = '34caad0073afbe9de51ce563815f03fe4701f44c7ff0e2c932e71f0694e9aa2b'
IDENTITY = (1, 0, 0, 1, 0, 0)


def read(path):
    return json.loads(path.read_text(encoding='utf8'))


def value(record, code, default=None):
    return next((v for c,v in record if c == code), default)


def pairs(path):
    with path.open('rb') as stream:
        record = []
        while code := stream.readline():
            code = int(code)
            raw = stream.readline().strip()
            try:
                v = raw.decode('utf8')
            except UnicodeDecodeError:
                v = raw.decode('gb18030',errors='replace')
            if code == 0 and record:
                yield record
                record = []
            record.append((code,v))
        if record:
            yield record


def dxf(path):
    with path.open('rb') as stream:
        sha = hashlib.file_digest(stream, 'sha256').hexdigest()
    if sha != SOURCE_SHA:
        raise ValueError('Unexpected 1120 CAD revision')
    blocks, entities = {}, []
    section = block = None
    for r in pairs(path):
        t = value(r,0)
        if t == 'SECTION':
            section = value(r,2)
        elif t == 'ENDSEC':
            section = None
        elif section == 'BLOCKS':
            if t == 'BLOCK':
                block = {'base':[float(value(r,k,0)) for k in (10,20,30)],'records':[]}
                blocks[value(r,2)] = block
            elif t == 'ENDBLK':
                block = None
            elif block is not None and t in ('INSERT','LINE','LWPOLYLINE'):
                block['records'].append(r)
        elif section == 'ENTITIES' and value(r,67,'0') != '1':
            entities.append({'handle':value(r,5),'block':value(r,2) if t=='INSERT' else '', 'records':[r]})
    return dict(blocks=blocks, entities=entities,sha256=sha)


def apply(m, p):
    a,b,c,d,x,y = m
    return (a*p[0]+b*p[1]+x, c*p[0]+d*p[1]+y)


def insert(r, block, parent):
    assert float(value(r,230,1)) == 1
    angle = math.radians(float(value(r,50,0)))
    sx, sy = (float(value(r,k,1)) for k in (41,42))
    a,b = math.cos(angle)*sx, -math.sin(angle)*sy
    c,d = math.sin(angle)*sx, math.cos(angle)*sy
    bx,by = block['base'][:2]
    x,y = float(value(r,10))-a*bx-b*by,float(value(r,20))-c*bx-d*by
    A,B,C,D,X,Y = parent
    return (A*a+B*c,A*b+B*d,C*a+D*c,C*b+D*d,*apply(parent,(x,y)))


def local(m, p):
    x,y = apply(m,p)
    return ((x-12800)*INCH,(y-8000)*INCH)


def bounds(points):
    return [min(x for x,y in points),min(y for x,y in points),max(x for x,y in points),max(y for x,y in points)]


def pose(mesh, center, yaw, scale, handles):
    return dict(mesh=mesh,position_m=[round(x,6) for x in (*center,0)],rotation_deg=round(yaw,6),
                scale=[round(x,6) for x in scale],source_handles=handles)


def outlines(doc):
    blocks = doc['blocks']
    equipment = []
    def visit(r, parent, chain):
        n = value(r,2)
        b = blocks[n]
        handles = chain+[value(r,5)]
        m = insert(r,b,parent)
        if n not in TABLE|ROLLER|{SF,DWS,'PKG_CARTON_SEALER'}:
            children = [z for z in b['records'] if value(z,0)=='INSERT']
            assert len(children)==1
            visit(children[0],m,handles)
            return
        lines = [z for z in b['records'] if value(z,0)=='LINE']
        if n in TABLE:
            rect, = [z for z in b['records'] if value(z,0)=='LWPOLYLINE']
            pts = list(zip([float(v) for k,v in rect if k==10],[float(v) for k,v in rect if k==20]))
        else:
            pts = [(float(value(z,k)),float(value(z,k+10))) for z in lines for k in (10,11)]
        x0,y0,x1,y1 = bounds(pts)
        center = local(m,((x0+x1)/2,(y0+y1)/2))
        w = (x1-x0)*math.hypot(m[0],m[2])*INCH
        h = (y1-y0)*math.hypot(m[1],m[3])*INCH
        yaw = math.degrees(math.atan2(m[2],m[0]))
        outer = bounds([local(m,(x,y)) for x in (x0,x1) for y in (y0,y1)])
        equipment.append(dict(block=n,source_handles=handles,center=center,size=[w,h],rotation=yaw,
                              aabb_m=[round(v,6) for v in outer]))
        if n==SF:
            # The centred 5700 mm pair is the carrying belt. The outer
            # 5385 mm lines are the lower frame, including its projecting feet.
            edges = [float(value(z,20)) for z in lines
                     if abs(abs(float(value(z,11))-float(value(z,10)))-5700)<1]
            assert len(edges)==2
            equipment[-1]['carrying_width_m']=abs(edges[1]-edges[0])*math.hypot(m[1],m[3])*INCH
        if n==DWS:
            equipment[-1]['entrance']=local(m,(0,430.193))
            equipment[-1]['sort_modules']=[local(m,(float(value(z,10))-275,float(value(z,20))))
                for z in b['records'] if value(z,0)=='INSERT' and value(z,2) in
                {'*U1882','*U1884','*U1886','*U1888','*U1890','*U1892','*U1894'}]
    for e in doc['entities']:
        if e.get('block') in TABLE|ROLLER|{DWS,SF,'PKG_CARTON_SEALER'} or e['handle'] in CONTAINERS:
            visit(e['records'][0],IDENTITY,[])
    return equipment


def cleaned(row):
    return {k:row[k] for k in ('mesh','position_m','rotation_deg','scale','source_handles')}


def touches(a,b,tol=0):
    return min(a[2],b[2])-max(a[0],b[0])>tol and min(a[3],b[3])-max(a[1],b[1])>tol


def inventory():
    rows = read(SRC/'operations/instances.json')['instances']
    audit = {v['source_handle']:v['add'] for v in read(SRC/'conveyor_audit_20261107/patch_manifest.json')['replace']}
    return [cleaned(audit.get(v['source_handles'][0],v)) for v in rows if '2D457E' not in v['source_handles']]


def dimensions(row, sizes):
    mesh = row['mesh']
    if mesh not in sizes:
        return None
    w,h = [n*s for n,s in zip(sizes[mesh],row['scale'])]
    yaw = math.radians(row['rotation_deg'])
    dx,dy = (abs(math.cos(yaw))*w+abs(math.sin(yaw))*h)/2,(abs(math.sin(yaw))*w+abs(math.cos(yaw))*h)/2
    x,y = row['position_m'][:2]
    return [x-dx,y-dy,x+dx,y+dy]


def junction_profiles(additions, contacts):
    """Cut only the six belt sections touching the two CAD side transfers."""
    profiles = {}
    for trunk, branch in contacts:
        trunks = [r for r in additions if r['source_handles'][0] == trunk]
        branches = [r for r in additions if r['source_handles'][0] == branch]
        assert all(r['rotation_deg']==0 for r in trunks)
        assert all(r['rotation_deg']==90 for r in branches)
        axis = trunks[0]['position_m'][0]
        nose = min(branches,key=lambda r:abs(r['position_m'][0]-axis))
        bx,by = nose['position_m'][:2]
        side = 1 if bx>axis else -1
        branch_half_width = .4*nose['scale'][0]
        outer_half_width = .44*nose['scale'][0]
        for index,r in enumerate(trunks):
            sy = r['scale'][1]
            dy = by-r['position_m'][1]
            def interval(halfwidth):
                return [max(-.5,(dy-halfwidth)/sy),min(.5,(dy+halfwidth)/sy)]
            opening = interval(outer_half_width)
            if opening[0]>=opening[1]:
                continue
            name = f'SM_MPR_SF_{trunk}_Side_{index}'
            r['mesh'] = name
            profiles[name] = dict(role='trunk',side=side,opening=opening,transfer=interval(branch_half_width))
        # Branch local +Y points towards CAD -X. Trim up to the *outer*
        # edge of the trunk frame. The flush transfer plate spans its rail bed.
        contact_x = axis+side*.44*trunks[0]['scale'][0]
        trim_y = (bx-contact_x)/nose['scale'][1]
        assert 0.4<side*trim_y<0.5
        name = f'SM_MPR_SF_{branch}_End'
        nose['mesh'] = name
        profiles[name] = dict(role='branch',side=side,trim_y=trim_y,
                              contact_world_x=contact_x,branch_world_y=by,
                              half_width_m=branch_half_width)
    assert len(profiles)==6
    return profiles


def prepare(doc):
    eq = outlines(doc)
    newids = {e['handle'] for e in doc['entities']}
    old = inventory()
    footprints, additions, removals, dws_checks = [],[],[],[]
    runs = []
    for e in eq:
        n, handles = e['block'],e['source_handles']
        x,y = e['center']
        w,h = e['size']
        yaw = e['rotation']
        footprints.append(dict(block=n,source_handles=handles,aabb_m=e['aabb_m']))
        if n in TABLE:
            additions.append(pose('SM_MPR_WorkTable',(x,y),yaw,(w,h/1.2,1),handles))
        elif n=='PKG_CARTON_SEALER':
            additions.append(pose('SM_MPR_CartonSealer',(x,y),yaw,(w/1.23211,h/1.9504,1),handles))
        elif n==DWS:
            start = e['entrance']
            terminals = [r for r in old if r['mesh']=='SM_MPR_CADFeedTerminal']
            errs = [min(math.dist(p,r['position_m'][:2]) for r in terminals) for p in e['sort_modules']]
            ramps = [r for r in old if r['mesh']=='SM_MPR_CADFeedRise120']
            first = min(ramps,key=lambda r:math.dist(start,r['position_m'][:2]))
            theta = math.radians(first['rotation_deg'])
            port = [first['position_m'][0]+1.4*math.sin(theta),first['position_m'][1]-1.4*math.cos(theta)]
            dws_checks.append(dict(handle=handles[0],terminal_center_errors_m=[round(v,5) for v in errs],
                                   entrance_port_gap_m=round(math.dist(port,start),5)))
        else:
            assert w>h
            ux,uy = math.cos(math.radians(yaw)),math.sin(math.radians(yaw))
            ends = [[x+sign*ux*w/2,y+sign*uy*w/2] for sign in (-1,1)]
            count = math.ceil(w/2)
            runs.append(dict(source_handles=handles,ends_m=ends,width_m=h,modules=count))
            is_sf = n==SF
            for i in range(count):
                off = w*((i+.5)/count-.5)
                mesh = 'SM_MPR_CADFeedBelt' if is_sf else 'SM_MPR_Conveyor2m'
                scale = (e['carrying_width_m']/.8,w/count,.69) if is_sf else (h,w/count/2,1)
                additions.append(pose(mesh,(x+ux*off,y+uy*off),yaw-90,scale,handles))
    counts = Counter(e['block'] for e in eq)
    assert [counts[n] for n in ('ASSETS_普通打包台','ASSETS_收货工作台',SF,DWS,'PKG_CARTON_SEALER')]==[179,12,46,3,9]
    assert sum(counts[n] for n in ROLLER)==12
    assert all(len(d['terminal_center_errors_m'])==7 and max(d['terminal_center_errors_m'])<.05
               and d['entrance_port_gap_m']<.05 for d in dws_checks),dws_checks
    sizes = {'SM_MPR_WorkTable':(1,1.2),'SM_MPR_CADFloorPlaceholder':(1,1.2),
             'SM_MPR_Conveyor2m':(1,2),'SM_MPR_ConveyorSupport':(1.295,.2)}
    elements = [e for e in eq if e['block']!=DWS]
    lines = [e for e in elements if e['block'] in ROLLER|{SF}]
    for row in old:
        mesh,h = row['mesh'],row['source_handles'][0]
        x,y = row['position_m'][:2]
        bb = dimensions(row,sizes)
        vanished = h not in newids
        old_receiving = vanished and -27<x<0 and -85<y<-26
        old_sealer = vanished and mesh=='SM_MPR_CartonSealer' and x>40 and y>35
        old_packing = vanished and mesh in ('SM_MPR_WorkTable','SM_MPR_CADFloorPlaceholder') and 42<x<157 and 38<y<66
        replaced_line = bb and mesh in ('SM_MPR_Conveyor2m','SM_MPR_ConveyorSupport') and any(touches(bb,e['aabb_m'],.02) for e in lines)
        replaced_table = bb and mesh in ('SM_MPR_WorkTable','SM_MPR_CADFloorPlaceholder') and any(touches(bb,e['aabb_m'],.035) for e in elements)
        # These obsolete branches occupy the new rack row / sealer line. The
        # feed ramps, mirrored curves and regrouped sorting terminal runs remain.
        old_branch = vanished and mesh=='SM_MPR_Conveyor2m' and h in {
            '2CB26B','2CB2B9','2CB309','2CB330','2CC630','2CD022','2CD070'}
        if old_receiving or old_sealer or old_packing or replaced_line or replaced_table or old_branch:
            removals.append(row)
    side_contacts = []
    for a,b in combinations(eq,2):
        if touches(a['aabb_m'],b['aabb_m'],.05):
            assert a['block']==b['block']==SF,(a,b)
            side_contacts.append([a['source_handles'][0],b['source_handles'][0]])
    # The measured outlet at 2D457E is the right-side port at -58.86 CAD Y.
    prior = read(SRC/'conveyor_connection_20261113/topology_validation.json')
    moved_right_edge = prior['geometry']['bounds_m'][0][1] - 3.9624
    discharge = next(r for r in runs if r['source_handles'][0]=='3B0ED6')
    port_gap = discharge['ends_m'][0][0]-moved_right_edge
    assert 0<=port_gap<.01
    receiving_branch = next(e for e in eq if e['source_handles'][0]=='3B1D2B')['aabb_m']
    side_end = discharge['ends_m'][1]
    assert abs(side_end[0]-receiving_branch[0])<.001 and receiving_branch[1]<side_end[1]<receiving_branch[3]
    return dict(schema_version=1,source_sha256=doc['sha256'],coordinates='CAD local metres, UE negates Y and yaw',
                removals=removals,additions=additions,moves=[],footprints=footprints,runs=runs,
                junction_profiles=junction_profiles(additions,side_contacts),
                validation=dict(configuration_counts=counts,dws_retained=dws_checks,
                    source_sf_side_contacts=side_contacts, receiving_outlet_gap_m=round(port_gap,6),
                    receiving_branch_side_gap_m=round(abs(side_end[0]-receiving_branch[0]),6)),
                assumptions=['Worktops use their dimensioned closed outline. Chairs and CAD personnel symbols are excluded.',
                'SF decks reuse the existing industrial belt profile scaled to the adjoining 1.035 m carrying surface.',
                'Nine nested layer-0 SF runs are additional to the 37 named top-level SF rows.',
                'DWS existing detailed feed components and all 21 terminal centres coincide with the corresponding regrouped CAD modules.'])


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--dxf',type=Path,default=Path('D:/Data/仓库数据/MPR/平面布局图_MPR规划图V1.1_ALL-IN-ONE_1120.dxf'))
    opts=parser.parse_args()
    doc=dxf(opts.dxf)
    result=prepare(doc)
    out=SRC/'cad_revision_1120/operations_patch.json'
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(result,ensure_ascii=False,indent=1),encoding='utf8')
    print(out,len(result['removals']),len(result['additions']),result['validation'])
