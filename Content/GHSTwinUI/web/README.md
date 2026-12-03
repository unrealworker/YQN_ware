# GHS 仓库业务面板

GHS 业务页面由 UE 内嵌浏览器加载，数据经 UE 原生 HTTPS 客户端读取。单独打开本地网页时，业务查询需要连接 UE。CAD 文件继续提供模型、坐标和库位身份映射。

## 业务视图

- 总览和库存显示接口数量、读取时间与数据完整水位。总览可查询仓库档案、仓库目录、库存完整性和服务状态。
- 打开仓库后，先从首个已绑定的 CAD 货架库位读取 20 个库位，再优先读取已有库存系统编号的地堆区。货架按页继续同步，成功后逐步扩大至每页 500 个。超时会缩小批量并从原位置重试，扫到末尾后补齐前段。场景设置中的“货架与货物”显示同步进度。
- 货架按托位显示货物。仅有区级库存的地堆按区显示：有货时该区所有 CAD 托位显示货箱，库存归零时全部收起，只保留底托。点击区内任一托位均可查看同一份全区件数和 SKU 明细。
- 订单页按完整拣货单号查询已完成单据及本单涉及的库位。可按操作时间筛选。当前线上契约没有全仓实时入库单、出库单列表。
- 追溯页默认打开本地回放。接口记录支持在 UTC 时间窗内查询已发布数据集，并读取订单、操作事件、库位、清单、质量与分块。任务操作由用户显式触发，包括创建、查询和取消。
- 设备页显示原生场景设备和可用的遥测。尚未提供的业务告警和设备遥测显示未接入。
- 场景设置提供视角、图层、标签和屋顶控制。退出本地回放后恢复实时场景状态。

## 数据与桥接

`live-inventory-client.js` 共用请求节流、去重和有界缓存。整仓汇总、可见库位列表和所选库位每分钟刷新，也可手动刷新。场景同步与前台业务共用网关节流，每两次请求至少间隔 5 秒。一轮场景同步完成后等待一分钟再开始下一轮；临时失败按原游标重试。数据服务返回的不可用状态会显示在对应业务视图。

库存列表每次按服务端游标最多读取 100 个库位，每页显示 20 个。60 秒缓存有效期内，同批翻页直接显示。进入尚未读取的批次时，使用服务返回的下一游标和数据来源继续读取。整仓汇总独立刷新。

`FGHSInventoryApi` 将页面操作限制到 GHS 服务契约，`FWarehouseJsonHttpClient` 负责异步 HTTPS、响应大小限制和 JSON 解码。项目游戏配置的 `[GHS.Inventory]` 节可设置 `BaseUrl`。网关凭据由原生运行环境变量 `GHS_GATEWAY_BEARER_TOKEN` 提供。

页面向原生调用 `window.ue.twin.command(JSON.stringify(payload))`。场景快照使用 `twinReceive`，显式点选使用 `twinSelect`，清空选择使用 `twinClearSelection`。开启 TwinDiagnostics 后原生可读取当前页面和显示内容。

## 订单测试回放

`replay-core.js` 负责时区、校验和命令时序；`replay.js` / `replay.css` 提供业务面板内的区间查询、订单列表、设备列表、事件列表和退出确认。设备或物料详情里的追溯入口进入同一查询页，不再展示旧版伪物料时间线，也不声称已关联该对象的真实轨迹。

区间按 `America/Los_Angeles` 解释，起止时间转换为 UTC 后必须相差至少 3,600 秒。夏令时切换造成的不存在时间直接拒绝，重复时间必须明确选择 PDT 或 PST。任意合法区间索引出相同的四个测试订单 `TEST-OUT-001` 至 `TEST-OUT-004`；选择任意订单均使用 `Content/GHSTwinUI/data/order-replay.json` 的同一组相对时间设备、路径和事件，循环至区间终点。本地订单保留 `TEST-OUT` 编号，追溯入口显示“本地回放”。

底部时间轴由独立透明页面 `replay-overlay.html` / `replay-overlay.js` 承载，放在 Unreal 场景区域底部的 168 设计像素高画布内，不占用业务面板。原生通过 `window.twinSetViewport(width, height)` 同步尺寸和 DPI。它提供播放/暂停、前后跳转 30 秒、1–64 倍速度、时间轴、设备跟随、全部/选中/关闭轨迹及回放全景。拖动时间轴先暂停，松开或失焦时只提交一次跳转，并按拖动前状态决定是否继续播放；到区间终点停住，可从头回放。

Unreal 是播放时钟、设备运动、装载动作和场景隔离的唯一执行方。开始回放时保存原场景状态，打开屋顶并临时隐藏、停用原场景设备（包括充电设施）；结束后恢复设备、图层、手动隐藏状态、屋顶和相机。网页仅显示原生状态、发送操作，独立浏览器预览不模拟 Unreal 设备运动。

主面板和透明时间轴均发送 `replayReady`，原生向两端调用 `window.twinReplayReceive(state)`。透明时间轴不发送普通 `ready`。命令均使用上文的 `window.ue.twin.command`：

| 动作 | 参数与用途 |
| --- | --- |
| `replayStart` | `orderId`、`startUtc`、`endUtc`；时间为 ISO 8601 UTC 字符串 |
| `replayPlay` / `replayPause` | 继续 / 暂停 |
| `replaySeek` | `time`：相对区间起点的秒数 |
| `replayRate` | `rate`：1、2、4、8、16、32、64 |
| `replaySelect` / `replayFollow` | `id`：选择 / 跟随设备；跟随传空字符串恢复自由视角 |
| `replayTrails` | `mode`：`all`、`selected` 或 `off` |
| `replayOverview` | 解除跟随并查看全部回放设备，不结束回放 |
| `replayEvents` | `start`、`end`：查看事件窗口；或 `reset: true` 返回当前时段 |
| `replayEndRequest` | 请求手动结束，显示确认弹窗 |
| `replayLeave` | `token`、`title`：保存网页内部操作，确认恢复后再执行 |
| `replayExitConfirm` / `replayExitCancel` | 确认结束并继续原操作 / 取消离开 |

状态包含 `active`、`preparing`、`playing`、`completed`、`time`、`duration`、`rate`、`startUtc`、`endUtc`、`orderId`、`isTest`、`followId`、`selectedId`、`trailMode`、`cycleDuration`、`error`，以及 `devices`、`events`、`markers`、可选的 `eventsWindow`。设备显示字段为 `id/type/title/state/loaded/visible/trip/load/capacity`；运动字段 `position/yaw/lift` 不参与整页重绘键，避免周期状态造成 DOM 重建或焦点丢失。

长区间关键事件按时间段聚合，标记保留实际 `count`、`rangeStart` 和 `rangeEnd`。点击聚合标记依次暂停、跳转到代表时间、选中关联设备并请求事件窗口；主面板自动切到关键事件，可查看后续或返回当前时段。原生每次最多返回 100 条事件、96 个聚合标记；时间轴进一步按像素间距合并，最多绘制 80 个标记，不为长区间无限增加 DOM 或场景设备。

离开由原生统一守卫。`navigate/select/focus/overview/preset` 等操作在回放中只请求退出，不先切页或移动相机；原生确认恢复后继续原操作。网页内部详情、返回、物料/设备追溯入口和重新选择时段使用唯一 `replayLeave.token` 保留目标参数，收到 `window.twinReplayContinue(token)` 后仅执行一次。确认时原生先发送 `active: false` 再发继续回调；取消时通过 `exitPending: false` 清理待执行操作并恢复原播放/暂停状态。弹窗文案来自 `exitTitle` / `exitActionLabel`，期间时间轴与场景操作锁定。

## 视觉与自适应

以 `Design/GHS_Twin_SaaS_Concept/Saas.pen` 和 `exports/current` 为当前设计，保留白色面板、灰蓝文字、蓝色数据和紧凑指标卡。设备模型图来自现有项目渲染，均注明模型预览。货架区域与地堆区域分别使用 warehouse-racks 与 warehouse-storage 场景图。视角预设为 overview（全仓）、top（俯视）、racks（货架区域）、floor（地堆区域）；缩略图为场景参考，不是实时摄像头。场景设置使用 assets/presets 下的 480×270 WebP 与异步解码，保留四张原始 PNG；生成脚本为 Scripts/ghs/build_ui_preset_thumbnails.py。

56px 导航 + 业务面板；宽度低于 440px 缩小间距，低于 360px 导航折为顶栏；宽面板提高并列信息密度。内容在面板内滚动，图表使用 SVG 自适应视口。页面切换使用 80ms 旧页淡出 + 140ms 新页淡入，旧内容保留到退出完成后才替换。周期快照在过渡期间合并，连续导航以最后一次目的地为准；透明度过渡保持底部固定动作的位置稳定。减少动态效果时立即切换，切换中更改该偏好也会安全结束过渡。详情返回保留列表筛选、分页、滚动与搜索焦点；翻页在旧页退出后回到顶部。

启动时 CEF 可能先给出 1×1 像素的临时纹理。`startup.js` 将整个页面及图表保持隐藏，背景统一为原生侧栏的 `#f4f6f9`；原生 `ready/replayReady` 握手立即发送，不等待页面呈现。收到有效原生设计尺寸、实际视口稳定且中文字体加载完成后，才按最新导航和快照生成首屏，留出两次布局机会后整体呈现。字体失败或 1.5 秒超时允许系统字体回退，尺寸条件不会超时放行。初始化门闩只运行一次，后续页面、数字和图表动效保持原规则。`window.TwinStartup.diagnostics()` 可查看首次渲染与呈现时的实际尺寸。

## 检查

运行 `node --test Content/GHSTwinUI/web/tests/*.test.js`。覆盖核验数量对账、负值与缺失值、台账管理状态、样例与全量边界、来源时间、场景快照隔离，以及桥接、CAD 选择、分页/过滤、过渡、焦点/滚动、DPI 与弹出筛选行为。追溯测试还覆盖最小时长、夏令时、固定测试订单、拖动/失焦提交、离开确认、一次性继续回调、事件聚合及有界事件窗口。

实际 CEF 业务接入验证结果可在 `Saved/GHSLiveReadAudit/business-runtime.json` 和同目录页面截图中查看。追溯的原生运动、取放托盘、跳转确定性、设备池、退出恢复与性能验证使用 `Scripts/ghs/verify_order_replay_runtime.py`，在独立的 `-game -RenderOffscreen -TwinDiagnostics` 进程内运行，证据输出到 `Saved/OrderReplay/Runtime/verification.json` 及同目录截图；脚本不改编辑器世界或保存地图。网页协议/DOM 测试和独立浏览器预览不能替代这项 Unreal 运行时验证。

浏览器渲染验证以 Unreal 内实际 CEF 截图和 `report` 为准。1920×1080、1366×768、600×900 三个窗口已检查实际面板，七页无水平溢出或图片失败；600 底部面板采用横向七导航，设备动作固定可见。三轮视觉评审见 `docs/GHS_TwinUI_TasteReview.md`。独立 taste inspector 的 Edge 启动在本机提前退出，未将静态/VM 测试当作浏览器视觉验证。

## 素材

`assets/agv.png`、`truck.png`、`forklift.png`、`stacker.png`、`charger.png` 复制自设计 `assets/visual-v4`；仓库图来自设计现有场景导出。DroidSansFallback 来自项目原 HUD，Apache-2.0，许可见 `assets/FONT-LICENSE.txt`。

本轮过渡与区域预设修改通过 taste-skill 静态检查（0 fail）；唯一提示为真实货位编号的两位补零，保留。过渡仅作用于透明度，不移动固定操作栏；区域图片已逐张核对为对应的货架与地堆场景。新过渡的真实 CEF 动态观感仍由原生联调复验。

诊断报告的 transition.recentPhases 保留当前导航的 out / in / idle 实际经过阶段（快速中断时最多 8 项），记录 performance.now() 的 atMs、当时计算 opacity、可见/目标视图和序号。周期快照保留该历史，下一次独立导航重置；此记录供 CEF 验收，不控制视觉行为。
