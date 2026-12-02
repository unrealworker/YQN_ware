const test=require('node:test');
const assert=require('node:assert/strict');
const {boot}=require('./harness');
const active={active:true,playing:true,time:230,duration:3600,rate:1,startUtc:'2026-10-23T16:00:00.000Z',endUtc:'2026-10-23T17:00:00.000Z',orderId:'TEST-OUT-001',devices:[{id:'REPLAY-FORK-01',type:'forklift',title:'人工叉车',state:'pickup',visible:true}],events:[],markers:[]};
function replay(){const a=boot();assert.equal(typeof a.window.twinReplayReceive,'function','Production replay is not wired');a.window.twinReplayReceive(active);a.flush();return a;}
test('exit confirmation distinguishes leaving for a destination from ending at the trace entry',()=>{
 const a=replay(),modal=a.elements['replay-exit-modal'];
 a.window.twinReplayReceive({...active,playing:false,exitPending:true,exitTitle:'停止追溯并前往库存？',exitActionLabel:'停止并前往库存'});
 assert.equal(modal.hidden,false);
 assert.match(modal.innerHTML,/停止追溯并前往库存？/);
 assert.match(modal.innerHTML,/停止后将恢复原场景，并前往库存。/);
 assert.match(modal.innerHTML,/选择继续，将恢复此前的播放状态。/);
 a.window.twinReplayReceive({...active,exitPending:false});assert.equal(modal.hidden,true);
 a.window.twinReplayReceive({...active,startUtc:'2026-11-01T08:30:00Z',time:3600,playing:false,exitPending:true,exitTitle:'停止追溯？',exitActionLabel:'停止并恢复场景'});
 assert.match(modal.innerHTML,/结束本次追溯？/);assert.match(modal.innerHTML,/结束并恢复场景/);assert.match(modal.innerHTML,/返回追溯入口/);
 a.listeners.keydown({key:'Escape'});a.listeners.keydown({key:'Escape'});
 assert.equal(a.commands.filter(c=>c.action==='replayExitCancel').length,1);
});
test('short ranges explain the disabled search, indexed results preserve the selected time for editing and reset when playback ends',()=>{
 const a=boot();a.window.twinNavigate('trace');const r=a.window.twinReplayUI;
 r.field('start','2026-10-23T05:00:00');r.field('end','2026-10-23T05:30:00');a.flush();
 assert.match(a.html(),/时间范围至少 1 小时，请调整结束时间/);assert.match(a.html(),/data-replay-action="query" disabled/);
 r.handle('duration',{hours:1});r.handle('query');a.flush();assert.match(a.html(),/修改时段/);assert.match(a.html(),/05:00 – 06:00/);assert.doesNotMatch(a.html(),/选择回放时段/);
 r.handle('range');a.flush();assert.match(a.html(),/选择回放时段/);assert.match(a.html(),/2026-10-23T05:00/);
 r.handle('query');r.receive({...active,eventsWindow:{start:0,end:720}});r.receive({active:false});a.flush();
 assert.match(a.html(),/选择回放时段/);assert.equal(r.view().tab,'devices');
});
test('native viewport hosts exactly one exit dialog and confirms the pending operation once',()=>{
 const hosted=boot({search:'?replayExitHost=viewport'});
 hosted.window.twinReplayReceive({...active,exitPending:true});
 assert.ok(hosted.elements['replay-exit-modal'].hidden);
 const a=replay();a.window.twinReplayReceive({...active,exitPending:true});
 const clicked={target:{closest:selector=>selector==='[data-exit-choice]'?{dataset:{exitChoice:'confirm-exit'}}:null}};
 a.listeners.click(clicked);a.listeners.click(clicked);
 assert.equal(a.commands.filter(c=>c.action==='replayExitConfirm').length,1);
});
test('trace replaces the old material lookup with time-indexed test orders',()=>{
 const a=boot();a.window.twinNavigate('trace');a.flush();assert.match(a.html(),/选择回放时段/);assert.ok(!a.html().includes('物料追溯'));
 const r=a.window.twinReplayUI;r.field('start','2026-10-23T09:00:00');r.field('end','2026-10-23T10:00:00');r.handle('query');a.flush();assert.equal((a.html().match(/data-id="TEST-OUT-/g)||[]).length,4);
 r.handle('start',{id:'TEST-OUT-002'});assert.deepEqual(JSON.parse(JSON.stringify(a.commands.at(-1))),{action:'replayStart',orderId:'TEST-OUT-002',startUtc:'2026-10-23T16:00:00.000Z',endUtc:'2026-10-23T17:00:00.000Z'});
});
test('active device rows group real IDs and switch the follow action with native state',()=>{
 const a=replay(),truck={id:'REPLAY-TRUCK-A',title:'装卸卡车 A',type:'truck',visible:true};
 a.window.twinReplayReceive({...active,devices:[active.devices[0],truck],followId:truck.id,selectedId:truck.id});a.flush();
 assert.match(a.html(),/人工叉车（1）/);assert.match(a.html(),/装卸卡车（1）/);
 assert.match(a.html(),/replay-device following selected/);assert.match(a.html(),/取消跟随/);
});
test('event waves fetch adjacent 12-minute windows and keep real event identity and follow mode',()=>{
 const a=replay(),r=a.window.twinReplayUI;
 r.handle('tab',{tab:'events'});
 assert.deepEqual(a.commands.at(-1),{action:'replayEvents',start:0,end:720});
 const event={id:'e-fault',type:'fault',time:66.130956,deviceId:'REPLAY-FORK-01',title:'人工叉车 · 电机过热'};
 const s={...active,playing:false,time:event.time,events:[event],eventsWindow:{start:0,end:720,total:1},selectedId:event.deviceId,followId:'REPLAY-TRUCK-A'};
 r.receive(s);a.flush();
 assert.match(a.html(),/data-id="e-fault" aria-pressed="true"/);
 const count=a.commands.length;r.handle('event',{id:event.id});
 assert.deepEqual(a.commands.slice(count),[{action:'replayPause'},{action:'replaySeek',time:event.time},{action:'replaySelect',id:event.deviceId}]);
 r.handle('wave',{direction:-1});assert.equal(a.commands.length,count+3);
 r.handle('wave',{direction:1});assert.deepEqual(a.commands.at(-1),{action:'replayEvents',start:720,end:1440});
 r.receive({...s,eventsWindow:{start:720,end:1440,total:0},events:[]});a.flush();
 assert.match(a.html(),/该时段暂无关键事件/);
 r.handle('wave',{direction:-1});assert.deepEqual(a.commands.at(-1),{action:'replayEvents',start:0,end:720});
});
test('completed session replaces its list with a restartable end card and resets the event window',()=>{
 const a=replay(),r=a.window.twinReplayUI;
 r.receive({...active,playing:false,completed:true,time:3600,eventsWindow:{start:720,end:1440,total:0}});a.flush();
 assert.match(a.html(),/回放已完成/);assert.match(a.html(),/10:00 PDT/);
 assert.doesNotMatch(a.html(),/replay-device-pick/);
 const count=a.commands.length;r.handle('restart');
 assert.deepEqual(a.commands.slice(count),[{action:'replayEvents',reset:true},{action:'replaySeek',time:0},{action:'replayPlay'}]);
 assert.equal(r.view().tab,'devices');
});
test('active native navigation waits for confirmation and native callback',()=>{
 const a=replay();assert.equal(a.window.twinState.page,'trace');a.click({action:'nav',page:'inventory'});a.flush();assert.equal(a.window.twinState.page,'trace');assert.equal(a.commands.at(-1).action,'navigate');
 a.window.twinReplayReceive({...active,active:false,playing:false});a.window.twinNavigate('inventory');a.flush();assert.equal(a.window.twinState.page,'inventory');
});

test('cancelling native navigation keeps the replay selection and does not start a destination transition',()=>{
 const a=replay(),selections=[];
 a.window.TwinMotion={navigation:()=>selections.push(a.window.twinState.page),beforePaint(){},afterPaint(){},diagnostics:()=>({}),text:()=>a.html()};
 a.click({action:'nav',page:'inventory'});
 a.window.twinReplayReceive({...active,exitPending:true});a.window.twinReplayReceive({...active,exitPending:false});a.flush();
 assert.equal(a.window.twinState.page,'trace');assert.ok(selections.every(page=>page==='trace'));
 assert.equal(a.window.twinReplayUI.view().state.time,230);
});
test('active JavaScript detail action retains its ID and executes only on matching continuation',()=>{
 const a=replay();a.click({action:'order',id:'OUT-20261020-121'});a.flush();const token=a.commands.findLast(c=>c.action==='replayLeave').token;assert.equal(a.window.twinState.detail,null);
 a.window.twinReplayReceive({...active,exitPending:true});a.window.twinReplayReceive({...active,active:false,exitPending:false});a.window.twinReplayContinue(token);a.flush();assert.equal(a.window.twinState.detail.id,'OUT-20261020-121');
 const depth=a.window.twinState.stack.length;a.window.twinReplayContinue(token);assert.equal(a.window.twinState.stack.length,depth);
});
test('cancelled leave preserves replay progress and clears a stale detail target',()=>{
 const a=replay();a.click({action:'material'});const token=a.commands.findLast(c=>c.action==='replayLeave').token;a.window.twinReplayReceive({...active,exitPending:true});a.window.twinReplayReceive({...active,exitPending:false});a.window.twinReplayContinue(token);a.flush();assert.equal(a.window.twinState.detail,null);assert.equal(a.window.twinReplayUI.view().state.time,230);
});
test('scene selection snapshots cannot replace the replay panel while isolation is active',()=>{
 const a=replay();a.window.twinReceive({selection:{kind:'device',id:'FORK-01'},equipment:[],facilities:[]});a.flush();assert.equal(a.window.twinState.detail,null);assert.match(a.html(),/TEST-OUT-001/);
});
test('native event windows open the event tab and paginate within the requested time window',()=>{
 const a=replay(),events=Array.from({length:100},(_,i)=>({id:'e'+i,time:100+i,type:'pickup',deviceId:'REPLAY-FORK-01',title:'取货完成'}));
 a.window.twinReplayReceive({...active,eventsWindow:{start:100,end:800,total:200},events});a.flush();
 assert.equal(a.window.twinReplayUI.view().tab,'events');assert.match(a.html(),/200 个事件/);assert.match(a.html(),/查看后续/);
 a.window.twinReplayUI.handle('events-next');assert.deepEqual(JSON.parse(JSON.stringify(a.commands.at(-1))),{action:'replayEvents',start:199.001,end:800});
 a.window.twinReplayUI.handle('events-reset');assert.deepEqual(JSON.parse(JSON.stringify(a.commands.at(-1))),{action:'replayEvents',reset:true});
});
test('motion-only updates preserve the replay panel render key while visible device state changes invalidate it',()=>{
 const a=replay(),r=a.window.twinReplayUI,key=r.key();
 a.window.twinReplayReceive({...active,time:231,devices:[{...active.devices[0],position:[1,2,3],yaw:45,lift:20}]});assert.equal(r.key(),key);
 a.window.twinReplayReceive({...active,devices:[{...active.devices[0],loaded:true,state:'carrying'}]});assert.notEqual(r.key(),key);
});
test('a fresh request for the same event window reopens events without hijacking the device tab on ordinary updates',()=>{
 const a=replay(),r=a.window.twinReplayUI,w={start:100,end:800,total:200,revision:1};
 a.window.twinReplayReceive({...active,eventsWindow:w});assert.equal(r.view().tab,'events');r.handle('tab',{tab:'devices'});
 a.window.twinReplayReceive({...active,time:231,eventsWindow:w});assert.equal(r.view().tab,'devices');
 a.window.twinReplayReceive({...active,eventsWindow:{...w,revision:2}});assert.equal(r.view().tab,'events');
});
test('visible remaining routes use one theme-blue cue and trucks still follow without route cues',()=>{
 const a=replay();a.window.twinReplayReceive({...active,devices:[
  {...active.devices[0],state:'moving',trailVisible:true,trailColor:'#356BFA'},
  {...active.devices[0],id:'REPLAY-FORK-02',state:'carrying',trailVisible:true,trailColor:'red;background:url(example)'},
  {id:'REPLAY-TRUCK-01',type:'truck',state:'loading',visible:true,trailVisible:true,trailColor:'#356BFA'}
 ]});a.flush();
 const rows=a.html().match(/<article class="replay-device[\s\S]*?<\/article>/g);
 assert.match(rows[0],/class="replay-trail-dot" style="--replay-trail-color:#356BFA"/);
 assert.match(rows[1],/class="replay-trail-dot" style="--replay-trail-color:#356BFA"/);
 assert.doesNotMatch(a.html(),/background:url/);
 assert.doesNotMatch(rows[2],/replay-trail-dot/);
 a.window.twinReplayUI.handle('follow',{id:'REPLAY-TRUCK-01'});
 assert.deepEqual(JSON.parse(JSON.stringify(a.commands.at(-1))),{action:'replayFollow',id:'REPLAY-TRUCK-01'});
});
test('native remaining-route visibility refreshes device cues without interpreting the state wording',()=>{
 const a=replay(),r=a.window.twinReplayUI,key=r.key();
 a.window.twinReplayReceive({...active,devices:[{...active.devices[0],state:'原生动作阶段',trailVisible:true,trailColor:'#356BFA'}]});a.flush();
 const visibleKey=r.key();assert.notEqual(visibleKey,key);assert.match(a.html(),/replay-trail-dot/);
 a.window.twinReplayReceive({...active,devices:[{...active.devices[0],state:'原生动作阶段',trailVisible:false,trailColor:'#356BFA'}]});a.flush();
 assert.notEqual(r.key(),visibleKey);assert.doesNotMatch(a.html(),/replay-trail-dot/);
});
test('pausing at a moving replay instant retains the remaining-route cue until native visibility changes',()=>{
 const a=replay(),moving={...active.devices[0],state:'carrying',trailVisible:true,trailColor:'#356BFA'};
 a.window.twinReplayReceive({...active,playing:false,devices:[moving]});a.flush();
 assert.match(a.html(),/replay-trail-dot/);assert.match(a.html(),/已暂停/);
 a.window.twinReplayReceive({...active,playing:false,trailMode:'off',devices:[{...moving,trailVisible:false}]});a.flush();
 assert.doesNotMatch(a.html(),/replay-trail-dot/);
});
test('stationary, hidden and unknown-route devices have no remaining-route cue',()=>{
 const a=replay();a.window.twinReplayReceive({...active,devices:[
  ...['idle','fault','pickup','unloading'].map((state,i)=>({...active.devices[0],id:'REPLAY-FORK-0'+(i+1),state,trailVisible:false,trailColor:'#356BFA'})),
  {...active.devices[0],id:'REPLAY-FORK-05',state:'moving',visible:false,trailVisible:true,trailColor:'#356BFA'},
  {...active.devices[0],id:'UNKNOWN',state:'moving',trailColor:'#356BFA'}
 ]});a.flush();
 assert.doesNotMatch(a.html(),/replay-trail-dot/);
 assert.match(a.html(),/class="replay-device-state fault">车辆故障/);
});
test('following a truck updates its camera action without a separate tutorial',()=>{
 const a=replay(),truck={id:'REPLAY-TRUCK-01',type:'truck',visible:true};
 a.window.twinReplayReceive({...active,devices:[truck],followId:truck.id});a.flush();
 assert.match(a.html(),/取消跟随/);assert.doesNotMatch(a.html(),/左键旋转|滚轮缩放/);
 a.window.twinReplayReceive({...active,devices:[truck],followId:''});a.flush();
 assert.match(a.html(),/跟随视角/);assert.doesNotMatch(a.html(),/取消跟随/);
});
test('native Chinese fault and waiting descriptions retain semantic status colours independently of route cues',()=>{
 const a=replay();a.window.twinReplayReceive({...active,devices:[
  {...active.devices[0],state:'故障停机',trailVisible:false,trailColor:'#356BFA'},
  {...active.devices[0],id:'REPLAY-FORK-02',state:'交叉通道让行',trailVisible:false,trailColor:'#356BFA'}
 ]});a.flush();
 assert.match(a.html(),/class="replay-device-state fault">故障停机/);
 assert.match(a.html(),/class="replay-device-state waiting">交叉通道让行/);
});
