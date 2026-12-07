"""Small runtime smoke check; leave the final 2D view for manual evaluation."""
import hashlib,json,math,time,traceback
from pathlib import Path
import unreal as u

ROOT=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
_run=None


class Verify:
    def __init__(self):
        self.world=u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()
        assert self.world
        self.pc=u.GameplayStatics.get_player_controller(self.world,0)
        self.pawn=self.pc.get_controlled_pawn()
        assert hasattr(self.pawn,'get_plan_proxy_report'),'Restart with the newly compiled editor module.'
        self.hud=self.pc.get_editor_property('twin_hud_widget')
        manifest=json.loads((ROOT/'Content/GHSTwinUI/data/plan-proxy.json').read_text(encoding='utf8'))
        self.manifest={row['source']:row for row in manifest['meshes']}
        self.names={source.rsplit('/',1)[-1] for source in self.manifest}
        self.out=ROOT/'Saved/GHSPlanProxy/runtime';self.out.mkdir(parents=True,exist_ok=True)
        self.report={'success':False,'stages':[]};self.handle=None;self.finished=False
        self.generator=self.run();self.deadline=time.monotonic()+90
        self.handle=u.register_slate_post_tick_callback(self.tick)

    def wait(self,condition,seconds=20):
        end=time.monotonic()+seconds
        while not condition():
            assert time.monotonic()<end,'Runtime condition timed out'
            yield

    def pause(self,seconds):
        end=time.monotonic()+seconds
        while time.monotonic()<end:yield

    def state(self):return json.loads(self.pawn.get_plan_proxy_report())

    def scale(self,cm_per_pixel):
        vp=self.hud.get_viewport_pixel_size()
        arm=cm_per_pixel*vp.x/(2*math.tan(math.radians(self.pawn.warehouse_camera.field_of_view/2)))
        # Keep the current 2D scene framing; only drive one explicit zoom target.
        self.pawn.transition_to_pose(self.pawn.get_actor_location(),arm,u.Rotator(pitch=-90,yaw=-90),
            vp,u.Vector2D(vp.x*.35,vp.y*.5),True,0.)

    def groups(self):
        result={}
        for actor in u.GameplayStatics.get_all_actors_of_class(self.world,u.Actor):
            for c in actor.get_components_by_class(u.HierarchicalInstancedStaticMeshComponent):
                mesh=c.static_mesh
                if mesh and mesh.get_name() in self.names:
                    # Hash values rather than Struct strings, which include addresses.
                    transforms=[]
                    for i in range(c.get_instance_count()):
                        t=c.get_instance_transform(i,False)
                        transforms.append([t.translation.x,t.translation.y,t.translation.z,t.rotation.x,t.rotation.y,t.rotation.z,t.rotation.w,t.scale3d.x,t.scale3d.y,t.scale3d.z])
                    result[c.get_path_name()]={'component':c,'mesh':mesh,'materials':[c.get_material(i) for i in range(c.get_num_materials())],
                        'count':c.get_instance_count(),'transforms':hashlib.sha256(json.dumps(transforms).encode()).hexdigest()}
        return result

    def shot(self,label):
        path=self.out/(label+'.png')
        u.SystemLibrary.execute_console_command(self.world,'Shot filename="'+path.as_posix()+'" -nosuffix',self.pc)
        for _ in range(4):yield

    def matches_stage(self,key):
        for old in self.originals.values():
            source=old['mesh'].get_path_name().split('.')[0]
            row=self.manifest[source]
            expected=row['simple'] if row.get('alwaysSimple',False) else source if key=='near' else row[key]
            if old['component'].static_mesh.get_path_name().split('.')[0]!=expected:return False
        return True

    def stage_ready(self,key):
        fixed=sum(row.get('alwaysSimple',False) for row in self.manifest.values())
        expected={name:0 for name in ('near','blend','simple')}
        expected['simple']=fixed
        expected[key]+=len(self.originals)-fixed
        state=self.state()
        return all(state.get(name)==count for name,count in expected.items()) and self.matches_stage(key)

    def run(self):
        yield from self.wait(lambda:self.hud.browser_ready)
        self.hud.command('{"action":"viewMode","value":"3d"}')
        yield from self.wait(lambda:not self.state()['active'])
        self.originals=self.groups()
        sources={old['mesh'].get_path_name().split('.')[0] for old in self.originals.values()}
        assert sources==set(self.manifest),(sources-set(self.manifest),set(self.manifest)-sources)
        self.hud.command('{"action":"viewMode","value":"2d"}')
        yield from self.wait(lambda:json.loads(self.hud.get_scene_controls_state())['viewMode']=='2d' and not self.pawn.is_pose_transition_active())
        for label,scale,key in (('close',2.,'near'),('near',9.,'near'),('transition',11.25,'blend'),('far',14.,'simple'),('high',24.,'simple')):
            self.scale(scale)
            yield from self.wait(lambda:self.stage_ready(key))
            yield from self.pause(.5)
            row=self.state();row['stage']=label
            assert abs(row['cmPerPixel']-scale)<.02,row
            self.report['stages'].append(row)
            yield from self.shot(label)
        switches=self.state()['switches']
        yield from self.pause(.6)
        assert self.state()['switches']==switches,'Stable high view keeps switching meshes'
        current=self.groups()
        assert self.matches_stage('simple')
        for path,old in self.originals.items():
            assert current[path]['count']==old['count']
            assert current[path]['transforms']==old['transforms']
            assert current[path]['mesh'].get_name()==old['mesh'].get_name()
        self.hud.command('{"action":"viewMode","value":"3d"}')
        yield from self.wait(lambda:not self.state()['active'])
        for path,old in self.originals.items():
            c=old['component']
            assert c.static_mesh==old['mesh'],path
            assert [c.get_material(i) for i in range(c.get_num_materials())]==old['materials'],path
        self.report['restored_3d']=True
        self.hud.command('{"action":"viewMode","value":"2d"}')
        yield from self.wait(lambda:json.loads(self.hud.get_scene_controls_state())['viewMode']=='2d' and not self.pawn.is_pose_transition_active())
        self.scale(14.)
        yield from self.wait(lambda:self.stage_ready('simple'))
        self.report.update(success=True,final=self.state(),source_types=len(sources),
            fixed_top_types=sum(row.get('alwaysSimple',False) for row in self.manifest.values()),
            instances=sum(v['count'] for v in self.originals.values()),manual_test_ready=True)

    def tick(self,dt):
        if self.finished:return
        try:
            assert time.monotonic()<self.deadline
            assert u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()==self.world
            next(self.generator)
        except StopIteration:self.close()
        except Exception:
            self.report['error']=traceback.format_exc();self.close()

    def close(self):
        self.finished=True
        if self.handle is not None:
            handle,self.handle=self.handle,None;u.unregister_slate_post_tick_callback(handle)
        self.report['callback_removed']=True
        (self.out/'report.json').write_text(json.dumps(self.report,indent=2),encoding='utf8')


def start():
    global _run
    if _run and not _run.finished:_run.close()
    _run=Verify()
    return str(_run.out)
