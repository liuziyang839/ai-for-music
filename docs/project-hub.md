# 工程中心与工程安全

工程中心启动时使用内存中的空闲 edit。此时 `session.get.project.path` 为 null，`scratch` 为 true，`dirty` 为 false。空闲 edit 可以接收旧版客户端发来的编辑命令。首次编辑时按需在工作区的 `.runtime/s` 下建立私有素材路径，显式保存时才发布工程。旧入口 `project.new` 仍由宿主识别。

## 工程目录和最近列表

每个工程保留 `project.aimusic` 和 `session.tracktionedit`。新建和复制生成新的工程 ID。位置参数指定父目录，新建在其中创建命名子目录。仅在省略名称时查找第一个可用的 `未命名 N`。

`.runtime/recent.txt` 保存 UTF-8 JSON 数组，最多 50 条。记录包含 `path`、`name`、`lastOpenedAt`（Unix 毫秒）、`pinned`、`starred`、`tags`、`lastOpenResult`（ok、failed 或 null）和 `error`。列表额外计算 `status`、`recoverable` 和 `metadata`。旧版绝对路径文本在读取时当作一条历史记录，下一次更新写入 JSON。保存不更新打开时间。启动打开失败保留原记录和错误。缺少清单时卡片显示 missing，历史打开结果仍可读取。

`.runtime/project-folders.json` 是额外扫描目录的绝对路径数组。扫描结果与最近记录按规范化路径合并。回收站 `.runtime/ProjectTrash/<id>/` 保存 `trash.json` 和原工程目录 `project/`。恢复需要原位置可用。Windows 的回收站目录移动要求工程与工作区位于同一卷。工程打开、重命名、移动、复制和恢复使用以工程目录为键的现有工程锁。

## 元数据和模板

`project-meta.json` 在保存时写入 BPM、调号、拍号、工程采样率、时长、轨道数、修改时间、宿主版本及封面。封面用轻量 JSON，每条轨道记录颜色及片段的起止秒数，最多 64 轨，每轨 128 个片段。界面能用同一数据绘制不同尺寸的缩略图。宿主无需在保存时生成图片或创建图形上下文。旧工程第一次列出时从会话 XML 补建侧车文件，只读卷可在内存产生同样的预览。

内置模板 ID 为 blank、arrangement、beat、vocals、mix。用户模板位于 `.runtime/ProjectTemplates/<id>/`，每个模板有工程清单、会话 XML 和 `template.json`。默认去除素材音频和录音片段，`includeMedia: true` 则把引用素材复制到可独立实例化的模板目录。创建可覆盖初始 BPM、调号、拍号和工程采样率。工程采样率是离线导出的默认值，实时设备仍使用音频设备自己的设置。

## 保存、退出和恢复

保存成功记录撤销栈基线。工程切换、创建、关闭和退出可以携带 `unsaved: "save"` 或 `"discard"`。宿主窗口关闭会在需要决定时发送 `afm_quit_requested`，界面使用 `app.quit` 提交选择。录音中的 edit 也会进入该流程。文件关联直开与启动偏好共用同一打开实现。启动偏好保存在宿主 Settings。

`.versions/` 内文件名由 manual 或 auto、时间戳和随机 ID 组成。自动保存默认保留 10 份，`autosave.set.versions` 可调整。合计上限为 50，先淘汰最旧的自动保存，再淘汰最旧的手动保存。版本记录保存 edit 状态，素材仍由工程管理。崩溃检测继续识别 `.autosave/active` 与 `recovery.tracktionedit`。旧的恢复快照也能列入版本选择。

另存使用目标同卷的 `.afm-stage-<id>`，先复制文件并重新绑定引用，再验证清单和会话。发布使用目录重命名。错误返回前销毁暂存目录。原工程手动保存的文件不会在另存期间被覆盖。保存副本时保留项目内媒体，外部媒体按 `collectExternal` 选择保留引用或复制。新的副本有独立项目 ID 和历史。

## 素材和归档

收集素材复制到 `Assets/`，修改引用归入单个撤销事务。撤销保留磁盘上的副本，方便重做。重链搜索优先采用已记录的 SHA-256 和大小。保存会为有效引用记录文件大小。缺少大小或哈希时按文件名匹配，同名候选有歧义时留给用户选择。

ZIP 包含 `archive-manifest.json` 和工程文件。索引逐项记录路径、字节数、SHA-256，导入要求其与 ZIP 条目一一对应。导出包体符合 ZIP32 大小限制。导入拒绝绝对路径、越界路径、符号链接和重复路径，将文件写到新暂存目录并校验后才发布。保留素材时会验证引用落在归档的新工程目录内。无素材归档保留绝对素材引用。

## 监听和长导出

轨道监听属性独立于录音布防。in 监听分配输入，auto 仅对已布防的分配输入监听，off 关闭监听。旧 edit 默认 auto。试听和监听输入不会进入离线导出。

主混音、分轨和耳返共用 Tracktion 的分块渲染和逐块文件写入。输出文件的最坏空间按声道、采样率、位深、时长和输出数量估算。导出未使用的旧时长上限已去掉，仍受工程时间轴和磁盘容量约束。结果的峰值和 RMS 同样分块计算。Windows 工单包含 `peakWorkingSetBytes` 便于对比不同长度的导出。
