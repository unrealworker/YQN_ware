# 二维远景代理试验实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development to implement this plan task-by-task.

**Goal:** 二维远景减少货架与托盘细结构闪烁，用户自行测试；三维完全使用原模型。

**Architecture:** 同一业务 HISM 在原网格、过渡复合网格、简化网格间切换，保持实例、碰撞、材质槽、库存 UV 和短名称。专用材质副本进行互补淡变；相机控制器仅在二维启用。极远时不再提交原网格顶点。

**Tech Stack:** UE 5.8 C++ / Editor Python / Geometry Script。

**Spec:** 用户本轮选方案 1 先试；截图尺度附近恢复实景，画面清晰、过渡平滑、保留配色；仅二维；做好用户测试。

## Global Constraints

- master 上工作，保留其他任务库存和地图的未提交修改。
- 不修改原三维资源，不交付视频或安装包。
- 原 HISM、可见性、实例顺序、库存自定义数据、碰撞、场景布局均保留。
- 参考截图只能估算尺度，首版完整细节阈值 9.5 cm/px，完整代理 13 cm/px；供用户手动微调。
- 退出二维、关闭试验或结束世界时恢复原始网格与材质。

## Review Focus

- 货架顶部空位必须能看见下层库存；不能用高位盖板遮住所有货物。
- 三维路径、货位点击和回放按网格短名识别仍有效。
- 库存 MID 参数持续同步；保留外部任务对源组件的变更。
- 阈值往返不反复重建实例；稳定机位不持续写材质。
- 缺资源、世界切换、资产替换安全退回原模型。

## Tasks

- [x] 构建 8 类货架、地堆和 26 类共享端架的独立简模、过渡网格；核对 UV、槽数、原资源哈希。
- [x] 复制原材质并添加互补过渡，生成只包含本试验资产的映射。
- [x] 实现二维相机生命周期控制和报告；原库存源文件不改。
- [x] 编译，验证近/过渡/远和三维恢复，留预览给用户测试。
- [x] 审核范围；本任务文件独立提交，按 master 约定推送。

## Execution notes

用户直接要求试验并自行测试，不增加设计审批。没有修改截图对应布局；不承诺未经动态验收的完全无闪烁。

## 2026-12-04 验证记录

- TestEditor Win64 Development 编译成功；原生自动测试 `Test.GHS.PlanProxy.ScaleAndRestore` 通过。
- 当前地图 PIE 验证 35 类、7686 个实例：9 cm/px 使用原网格，11.25 cm/px 使用互补过渡，14 cm/px 使用简模。每个组件均核对完整资源路径。
- 原实例数量和变换保持一致，稳定远景不反复切换网格。全部 35 组切回 3D 后，原网格与材质对象一致；结束 PIE 未出现还原错误。
- 70 个新网格、16 个专用材质已保存；全部 35 个源网格文件哈希未变。代理与源材质槽、库存标记、碰撞及报告包围盒匹配。
- 已查看近景、过渡和远景截图；实际移动时的闪烁与过渡观感由用户验收，截图不能证明动态无闪烁。本轮不交付视频或安装包。

## 使用与重建

- 进入 2D 自动启用，缩近恢复原模型；3D 不启用。运行时可用相机的 `bEnablePlanProxy` 关闭试验，`PlanProxyNearCmPerPixel` / `PlanProxyFarCmPerPixel` 调整阈值。
- 简化保留真实各层货位顶面，以原库存遮罩决定是否显示；蓝梁保留双边条带，端架仅保留顶面。材质沿用原色与明暗，不添加模糊滤镜。
- 资源映射在 `Content/GHSTwinUI/data/plan-proxy.json`，新资源仅位于 `Content/GHSZcoolSmartFactory/PlanProxyTrial`。
- 在编辑器非 PIE 状态依次执行 `Scripts/ghs/build_plan_proxy_trial.py` 和 `Scripts/ghs/build_plan_proxy_materials.py` 的 `main()` 可重建。后者会校验源材质哈希，源材质变化需显式更新对应副本，不能无声复用旧副本。
- PIE 中执行 `Scripts/ghs/verify_plan_proxy_runtime.py` 的 `start()` 可复核完整路径切换与 3D 还原，结果写入本地 `Saved/GHSPlanProxy/runtime/report.json`，最后停在 2D 远景。
