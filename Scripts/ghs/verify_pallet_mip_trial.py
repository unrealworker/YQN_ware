"""Bounded A/B capture in the existing PIE; state/handles belong to one object.

Import as a module. start() never saves a map or changes project settings.
stop() unregisters first, restores console settings and original pallet assets.
"""
import csv
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import statistics
import time
import traceback

import unreal as u
import preview_pallet_mip_trial as preview

ROOT=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
_run=None


def xyz(v): return [v.x,v.y,v.z]


class Verification:
    def __init__(self, motion=True, motion_distance=12000):
        self.handle=None
        self.finished=False
        self.old={}
        self.capturing=False
        self.motion=motion
        self.motion_distance=motion_distance
        self.out=ROOT/'Saved/VisualAudit/20261204'/('pallet-check-'+datetime.now().strftime('%H%M%S'))
        self.out.mkdir(parents=True)
        self.world=u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()
        assert self.world,'Start PIE first.'
        self.pc=u.GameplayStatics.get_player_controller(self.world,0)
        self.hud=self.pc.get_editor_property('twin_hud_widget')
        self.pawn=self.pc.get_controlled_pawn()
        self.map=ROOT/'Content/Maps/GHS_CAD_NormalWarehouse_ZcoolSmartFactory.umap'
        self.report={'success':False,'stage':'start','map_before':self.map_hash(),'views':[],
                     'motion':[],'output':str(self.out)}
        self.generator=self.run()
        self.handle=u.register_slate_post_tick_callback(self.tick)

    def map_hash(self): return hashlib.sha256(self.map.read_bytes()).hexdigest()
    def write(self): (self.out/'report.json').write_text(json.dumps(self.report,ensure_ascii=False,indent=2),encoding='utf8')
    def cmd(self,s): u.SystemLibrary.execute_console_command(self.world,s,self.pc)
    def pause(self,seconds):
        deadline=time.monotonic()+seconds
        while time.monotonic()<deadline: yield
    def wait(self,predicate,seconds=30):
        deadline=time.monotonic()+seconds
        while not predicate():
            assert time.monotonic()<deadline,'Timeout: '+self.report['stage']
            yield
    def pose(self):
        camera=self.pawn.warehouse_camera
        p=camera.get_world_location();r=camera.get_world_rotation()
        vp=self.hud.get_viewport_pixel_size()
        return dict(camera=xyz(p),rotation=[r.pitch,r.yaw,r.roll],
                    pivot=xyz(self.pawn.get_actor_location()),fov=camera.field_of_view,
                    arm=self.pawn.spring_arm_component.target_arm_length,viewport=[vp.x,vp.y],
                    perspective=camera.projection_mode==u.CameraProjectionMode.PERSPECTIVE)
    def focus(self,distance,shift_pixels=0.):
        vp=self.hud.get_viewport_pixel_size()
        units=2*distance*math.tan(math.radians(self.pawn.warehouse_camera.field_of_view*.5))/vp.x
        shift=units*shift_pixels
        self.pawn.transition_to_pose(u.Vector(self.pivot[0]-math.sin(math.radians(60))*shift,
            self.pivot[1]+math.cos(math.radians(60))*shift,0),distance,
            u.Rotator(pitch=-65,yaw=60),vp,u.Vector2D(vp.x*.35,vp.y*.5),True,0.)
    def validate_pose(self,distance):
        pose=self.pose()
        assert pose['perspective'] and abs(pose['arm']-distance)<.1,pose
        assert abs(pose['rotation'][0]+65)<.001,pose
        assert not self.pawn.is_pose_transition_active()
        return pose
    @staticmethod
    def same_pose(a,b):
        for key in ('camera','rotation','pivot','viewport'):
            assert max(abs(x-y) for x,y in zip(a[key],b[key]))<.01,(key,a,b)
        assert abs(a['fov']-b['fov'])<.001
    @staticmethod
    def png_complete(path):
        try:
            with path.open('rb') as f:
                f.seek(-12,2)
                return f.read()==b'\x00\x00\x00\x00IEND\xaeB`\x82'
        except (OSError,ValueError): return False
    def shot(self,label):
        path=self.out/(label+'.png')
        self.cmd('Shot filename="'+path.as_posix()+'" -nosuffix')
        yield from self.wait(lambda:self.png_complete(path),15)
        return str(path)
    @staticmethod
    def csv_complete(path):
        try: rows=list(csv.reader(path.read_text(encoding='utf-8-sig').splitlines()))
        except OSError: return None
        if len(rows)<123 or '[HasHeaderRowAtEnd]' not in rows[-1]: return None
        names=rows[-2];metrics={}
        for name in ('FrameTime','GPUTime','GameThreadTime','RenderThreadTime','GPU/TemporalSuperResolution','GPU/Prepass','GPU/Basepass'):
            assert name in names,name
            values=[float(row[names.index(name)]) for row in rows[11:-12]]
            metrics[name]={'median_ms':statistics.median(values),'p95_ms':sorted(values)[int(.95*(len(values)-1))]}
        return metrics
    def profile(self,label):
        filename=self.out.name+'-'+label+'.csv'
        path=ROOT/'Saved/Profiling/CSV'/filename
        self.capturing=True
        self.cmd('CsvProfile STARTFILE='+filename)
        self.cmd('CsvProfile FRAMES=120')
        yield from self.wait(lambda:self.csv_complete(path) is not None,45)
        self.capturing=False
        return {'file':str(path),'metrics':self.csv_complete(path)}
    def run(self):
        yield from self.wait(lambda:self.hud.browser_ready and self.hud.get_viewport_pixel_size().x>0)
        for name,value in {'t.MaxFPS':'60','r.GPUCsvStatsEnabled':'1','csv.CompressionMode':'0'}.items():
            current=u.SystemLibrary.get_console_variable_string_value(name)
            assert current!='',name
            self.old[name]=current;self.cmd(name+' '+value)
        self.hud.command('{"action":"viewMode","value":"3d"}')
        yield from self.wait(lambda:json.loads(self.hud.get_scene_controls_state())['viewMode']=='3d')
        assert self.hud.open_warehouse()
        yield from self.wait(lambda:self.hud.is_interior_available() and not self.pawn.is_pose_transition_active())
        yield from self.pause(2)
        self.session=preview.start()
        component=self.session.rows[0]['component']
        self.pivot=xyz(component.get_instance_transform(0,True).translation)
        self.pivot[2]=0.
        self.report.update(instances=component.get_instance_count(),pivot=self.pivot,
            history=u.SystemLibrary.get_console_variable_string_value('r.TSR.History.ScreenPercentage'),
            screen_percentage=u.SystemLibrary.get_console_variable_string_value('r.ScreenPercentage'),
            mask_mip_bias=self.session.rows[0]['trial'].get_scalar_parameter_value('PalletMaskMipBias'),
            texture_bytes=u.load_asset(preview.PREFIX+'/Textures/T_PalletDeckMask').blueprint_get_memory_size())
        assert self.report['history']=='100' and self.report['texture_bytes']>0
        for label,distance in (('near',900),('mid',4500),('far',12000)):
            baseline=None
            for enabled in (False,True):
                name=label+('-mip' if enabled else '-original')
                self.report['stage']=name;self.write()
                preview.toggle(enabled);self.focus(distance)
                yield from self.pause(2)
                pose=self.validate_pose(distance)
                if baseline:self.same_pose(baseline,pose)
                else:baseline=pose
                screenshot=yield from self.shot(name)
                row={'name':name,'pose':pose,'screenshot':screenshot}
                if label in ('mid','far'):
                    row['profile']=yield from self.profile(name)
                    self.same_pose(pose,self.validate_pose(distance))
                self.report['views'].append(row);self.write()
        if self.motion:
            for enabled in (False,True):
                label='motion-'+('mip' if enabled else 'original')
                self.report['stage']=label;self.write()
                preview.toggle(enabled);self.focus(self.motion_distance)
                yield from self.pause(2)
                for i in range(12):
                    self.focus(self.motion_distance,i*.4)
                    for _ in range(3):yield
                    pose=self.validate_pose(self.motion_distance)
                    screenshot=yield from self.shot(label+'-'+str(i).zfill(2))
                    self.report['motion'].append(dict(variant=label,index=i,distance_cm=self.motion_distance,shift_pixels=i*.4,pose=pose,screenshot=screenshot))
                self.write()
        # A second original sample detects drift from other GPU users.
        preview.toggle(False);self.focus(12000)
        yield from self.pause(2)
        self.report['repeat_original']=yield from self.profile('far-original-repeat')
        self.report['inventory']=json.loads(self.pc.storage_capacity.get_report_json())
        self.report['map_after']=self.map_hash()
        assert self.report['map_after']==self.report['map_before']
        self.report['success']=True;self.report['stage']='complete';self.write()
    def tick(self,delta):
        if self.finished:return
        try:
            assert u.get_editor_subsystem(u.UnrealEditorSubsystem).get_game_world()==self.world,'PIE ended'
            next(self.generator)
        except StopIteration:self.finish()
        except Exception:
            self.report.update(stage='failed',error=traceback.format_exc())
            self.finish()
    def finish(self):
        # Disable the callback before cleanup; a cleanup failure must not loop.
        self.finished=True
        if self.handle is not None:
            handle,self.handle=self.handle,None
            u.unregister_slate_post_tick_callback(handle)
        errors=[]
        try:preview.stop()
        except Exception:errors.append(traceback.format_exc())
        editor=u.get_editor_subsystem(u.UnrealEditorSubsystem)
        cleanup_world=editor.get_game_world() or editor.get_editor_world()
        if cleanup_world:
            # These settings are process-wide, even if PIE ended mid-test.
            def cleanup_cmd(value):
                u.SystemLibrary.execute_console_command(cleanup_world,value)
            if self.capturing:cleanup_cmd('CsvProfile STOP')
            for name,value in self.old.items():
                try:cleanup_cmd(name+' '+value)
                except Exception:errors.append(traceback.format_exc())
        self.report['cleanup_errors']=errors
        self.report['callback_removed']=self.handle is None
        self.write()


def start(motion=True, motion_distance=12000):
    global _run
    stop()
    _run=Verification(motion,motion_distance)
    return str(_run.out)


def stop():
    if _run and not _run.finished:
        _run.report.update(stage='stopped')
        _run.finish()
