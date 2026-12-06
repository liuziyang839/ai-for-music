# 四款 DAW 的制作流程对照

对照范围为 Cubase Pro 15、FL Studio、Ableton Live 12 和 Logic Pro for Mac 的官方手册，以及本项目已接通的桌面、音频引擎和 MCP 功能。编曲、步进、场景与录音共用工程轨道、插件和撤销历史。

## Cubase Pro

- **乐器轨和检查器。** 轨道头的编辑乐器按钮让音源随轨道可达。检查器把路由、轨道版本、和弦跟随和表情映射放在当前轨道上下文里。我们已接入一键打开音源，在检查器中设置输出、发送和版本，并可在和弦轨生成联动声部。轨道的奏法名可以直接用于钢琴卷帘里的片段标记。 [轨道按钮](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/tracks_about/tracks_about_track_controls_r.html) · [检查器](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/tracks_about/tracks_about_inspector_sections_r.html) · [表情映射](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/expression_maps/expression_maps_c.html)
- **音频编辑和多次录音。** 事件级淡变让同一个源文件的不同片段有不同收尾。Comp 工具让演唱者循环录几遍，再逐句选用不同录次。本项目已有独立片段增益、波形淡变手柄、同轨交叉淡变、循环录音、区间补录和按范围选录次，也可以用检测到的起音切片或对齐。 [淡变与事件音量](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/fades_crossfades_and_envelopes/fades_crossfades_and_envelopes_c.html) · [录次合成](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/track_handling/track_handling_assembling_operations_c.html) · [瞬态点](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sample_editor_hitpoints/sample_editor_hitpoints_c.html)
- **MixConsole 与 Control Room。** 分组通道适合把鼓或和声汇总处理，效果通道让多条轨共享混响。Cue Mix 给录音者独立的耳返。我们已接入分组、嵌套输出、发送返回、效果器侧链、音源多输出与最多 4 路独立耳返混音（Control Room Cue Mix，支持逐轨推子前/后发送与声像、主静音/独奏隔离、独立节拍器与“只进耳返”、多声道立体声对路由、`cue.listen` 零改工程监听切换、`cue.copy_main` 一键复制主混音及 `render.cue` 离线导出），并已用确定性脉冲验收包括耳返在内的托管实时与离线延迟补偿，稳定路径偏差为 0 样本。播放中切换延迟仍有过渡错位及丢脉冲，相关严格测试保留失败；实体多声道声卡和商业插件组合继续单独验收。界面在底部「耳返」面板：每个耳返一列、每条轨一行，格子里是这条轨送进耳返的电平、声像和推子前/后；列头选输出声道对、监听、静音，列尾是耳返总量、电平表和耳返节拍器。轨道右键可禁用轨道（主输出和耳返都不再处理它）。 [本产品延迟补偿验收](latency-compensation.md) · [分组通道](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/tracks_about/tracks_about_group_channel_tracks_c.html) · [分组与效果通道](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/vst_connections/vst_connections_group_and_fx_channels_adding_t.html) · [Cue Mix](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/control_room/control_room_cue_mix_setting_up_t.html)
- **Control Room 监听、通道工具与主输出表。** Cubase 的 Control Room 有 AFL/PFL 监听键，Logic 和 Cubase 都有单轨时间偏移（Track Delay）与独奏保护（Solo Safe）。本项目的混音台通道条上：L 键单独监听一条或多条通道（监听区选 AFL 推子后 / PFL 推子前，只改变你听到的声音，不进撤销、不影响导出），右键 S 开关独奏保护，⏱ 可上下拖动设 ±250 ms 时间偏移（负值借助延迟补偿提前发声，导出同样生效，可进混音快照）。轨道名右键可把整条通道（音源、插入效果、推子、声像、极性、时间偏移和按返回轨名称对应的发送）存成通道条预设，再套到别的轨。主输出条下方的相位相关条和 K-System 读数点开是主输出表：瞬时/短期/积分响度、LRA、真峰值、K-20/K-14/K-12 RMS 表和 1 或 5 分钟响度历史。频谱均衡器可切换线性相位（约 48 ms 延迟由延迟补偿对齐），并能“学习”这条轨的平均频谱后按参考曲自动生成 8 段匹配曲线（一步撤销，可再手调）。AI 混音助手在工程没有混响/延迟返回轨时会建议新建一个并按角色给出发送量。

## FL Studio

- **Channel Rack 与 Playlist。** 步进输入把鼓组或短旋律变成可以点亮的格子，Playlist 可以反复摆放同一个 Pattern。本项目的鼓组编辑器支持单轨共享节奏、连打、逐格力度与偏移；同时工程级跨轨 Pattern（`pattern.*`）支持把多条乐器轨（含鼓组采样器轨）的声部收进同一个 Pattern，在时间线或场景行一键整组摆放、移动、复制、裁剪、另存唯一变奏（`make_unique`）或解除为普通 MIDI，并在任一引用片段上编辑音符时同步刷新所有摆放处，而混音、插件和自动化仍保留在各自轨道上。界面上的 Pattern 面板左侧是库，右侧每条轨一组步进行（鼓组轨每种鼓声一行），底部列出每处放置并可独立成变奏或解除；在编曲里框选几条轨上同一段的片段，右键「合成 Pattern」即可原位替换。 [Channel Rack](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/channelrack.htm) · [Playlist](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)
- **钢琴卷帘。** FL 的音符编辑、音阶辅助和力度操作适合快速改旋律和节奏。我们已有绘制、选择、移调、力度、量化、和弦印章、随时间线变化的调内音提示，以及带预览的律动调整。多轨参考音符、把选定音符转成琶音和逐音符切分待接入。钢琴卷帘工具栏的「逻辑」按钮（Ctrl+Alt+E）打开逻辑编辑器，类似 Cubase Logical Editor 与 Logic Transform：先写「找到这些音符」的条件（音高、音名、力度、长度、格内位置、小节拍位、和弦中的位置等，全部满足），再写「然后这样改」的动作，模式有选中、修改、删除、叠加副本；每改一条规则，钢琴卷帘都会实时高亮命中音符并用虚线画出结果，应用为一个撤销步骤，内置 14 个常用预设并可保存跨工程的个人预设，AI 与 MCP 也能调用同一套规则（`midi.logical`）。 [Piano roll](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll.htm) · [Logical Editor](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/logical_editor/logical_editor_c.html)
- **插件和混音路由。** 点 Channel Rack 的音源可立即进入插件。Wrapper 提供旁通、预设和参数相关操作。FL 的乐器、Pattern 和混音通道可独立分配。我们在轨道、设备和混音台提供插件入口，采用一轨一通道的默认结构，并允许在通道条更改输出或添加并行发送。宿主音色库已有预设和收藏，鼓垫可试听采样，全局可视化路由仍待实现。 [插件窗口](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings.htm) · [Wrapper](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm) · [混音路由](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/mixer_iorouting.htm)

## Ableton Live

- **Device View 与 Racks。** 在同一个底部面板里看插入顺序、旁通和常用参数，切换轨道即可切换设备链。我们的设备面板可调公开参数、跳到自动化、打开原厂界面和保存预设，并可在一个插槽内分流效果或叠加音源。 [设备视图](https://www.ableton.com/en/live-manual/12/working-with-instruments-and-effects/) · [Racks](https://www.ableton.com/en/live-manual/12/instrument-drum-and-effect-racks/)
- **Send 和 Return。** 多个源轨可共享同一条处理链，各自决定送入多少。我们的返回轨使用独立推子和插入效果，发送量能画自动化，也可从混音台和检查器访问。 [Live 混音](https://www.ableton.com/en/live-manual/12/mixing/)
- **Session View 与 Arrangement。** 场景按量化时点触发多个循环，适合先试验组合，再把演奏写回时间线。本项目的网格已接通单元和整行启动、每轨播放来源、场景演奏写回及 MCP。 [Session View](https://www.ableton.com/en/live-manual/12/session-view/)
- **Warp 与录次。** Warp 标记把源音频中的锚点对到拍点，允许改变时长同时保留音高。Take Lanes 把备选录次保留在主轨下。本项目的单个音频片段可手动设置 Warp 锚点，另用录次面板划选多遍录音。 [Warp](https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/) · [Comping](https://www.ableton.com/en/live-manual/12/comping/)

## Logic Pro

- **插件插入与音色库。** 插入插件会打开窗口，也可单击插槽重新打开。Library 的 Patch 能保存通道的乐器、效果、路由和控制映射。我们的 VST3 原厂界面负责选择工厂音色，宿主音色库负责搜索和复用调好的单个设备、效果链或整轨音色，并显示缺失插件。整轨音色已能带上宏映射，目标工程路由待扩展。 [插件窗口](https://support.apple.com/en-nz/guide/logicpro/lgcpbc21a1fd/mac) · [Patches](https://support.apple.com/en-mide/guide/logicpro/lgcp2bc4b02f/10.7/mac/11.0)
- **发送的取样位置。** Logic 区分推子前、推子后声像前、推子及声像后。我们提供推子前和推子及声像后两种常用位置。需要把发送跟随音量而与声像分离的工作流仍待补充。 [Logic 发送信号流](https://support.apple.com/en-mo/guide/logicpro/lgcp8ea0091c/10.7/mac/11.0)
- **录音整理和轨道管理。** Quick Swipe 可以从多个录次里快速划选所需句子，Track Stacks 可以折叠相关轨道，也可把子轨送入同一处理链。我们的音频录次已可在下方编辑器划选，合成片段保留在原轨。文件夹、可汇总混音的轨道组和 Flex Pitch 类音高编辑仍待补。 [录次合成](https://support.apple.com/guide/logicpro/comping-overview-lgcp317d758e/10.7/mac/11.0) · [Track Stacks](https://support.apple.com/en-mide/guide/logicpro/lgcpff35e7f2/mac) · [Flex Pitch](https://support.apple.com/guide/logicpro/edit-pitch-and-timing-with-flex-pitch-lgcpc53e6bef/10.7/mac/11.0)
- **Step Sequencer 与 Live Loops。** 步进用于编辑 Pattern，网格演奏可写回 Tracks 区域。我们的普通步进可编辑编曲或场景 MIDI。鼓组节奏加入独立行长度、逐格时值及场景引用，捕捉后可写回普通片段。逐行倒放与旋转、逐步自动化仍待接入。 [Step Sequencer](https://support.apple.com/en-gb/guide/logicpro/lgcp39acefc9/mac) · [录制 Live Loops](https://support.apple.com/guide/logicpro/record-a-live-loops-performance-lgcp1bc339cf/10.7/mac/11.0)

## 分轨交付

- **Cubase Pro** 在同一导出界面选择多个通道，并区分通道设置、分组及发送的处理范围。本项目把顶层分组和共享返回分别导出，让接收方能独立调节鼓组和混响。 [音频混音导出选项](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/export_audio_mixdown/export_audio_mixdown_options_r.html)
- **FL Studio** 可拆分混音器轨道批量导出，也能带上主输出。我们的逐轨重混保留素材轨效果和自动化，主混音可另存为参考。 [导出工程](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/fformats_save_export.htm)
- **Ableton Live** 建议从统一起点导出等长的分轨，提供将返回及主输出效果并入各轨的选项。我们的两种方式都保留同一起点和长度；主输出前分轨把共享返回独立保留，分轨与参考混音的处理范围在导出界面中可见。 [Live 分轨导入与导出](https://help.ableton.com/hc/en-us/articles/360000843404-Importing-and-exporting-stems)
- **Logic Pro** 支持导出指定轨道、范围和效果尾音，并可选是否带上音量、声像自动化。本项目可按轨选择范围和尾音，轨道音量与声像自动化随分轨保留。 [导出轨道音频](https://support.apple.com/en-au/guide/logicpro/lgcpb27f70f9/10.7/mac/11.0)

## 外部侧链

- **Cubase Pro** 在效果器里管理每个侧链输入，可添加多个来源、调发送量和切换推子前后。多来源适合让一段旁白和额外提示音共同压低伴奏。本项目从效果器插槽直达来源选择。独立的侧链发送量、推子前取样和多输入选择仍待扩展。 [侧链路由面板](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/audio_effects/audio_effects_side_chain_input_setup_r.html)
- **FL Studio** 把侧链与常规混音发送区分开，可让鼓声只做触发。VST Wrapper 还能映射额外的输入。本项目的素材轨同样能静音后继续触发，输出、返回发送和侧链共用回授检查。 [Fruity Limiter](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Fruity%20Limiter.htm) · [VST Wrapper](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm)
- **Ableton Live** 在设备处提供外部源选择。原生 Compressor 还可单独试听触发信号，配合滤波器隔离底鼓频段。本项目的设备面板可直接切换来源，默认取推子后信号。独立监听及更多取样位置待补。 [Compressor](https://www.ableton.com/en/live-manual/12/live-audio-effect-reference/#compressor) · [路由取样位置](https://www.ableton.com/en/live-manual/12/routing-and-i-o/#internal-routing-points)
- **Logic Pro** 用统一的插件抬头菜单选择来源，在插槽旁提示当前连接。本项目在插槽用 **SC** 显示连接状态，设备面板显示轨道名。硬件输入直连和来源搜索待补。 [Logic Pro 插件窗口](https://support.apple.com/en-nz/guide/logicpro/lgcpbc21a1fd/mac)

## 一个音源的多个输出

- **Cubase Pro** 在音源控制区按需激活输出，并允许 MIDI 轨使用机架中的音源。本项目也在音源旁按输出启用，并增加了片段级 MIDI 通道。以后可把同一音源的不同 MIDI 通道分到独立编曲轨。 [VST 乐器控制](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/vst_instruments/vst_instrument_controls_r.html) · [添加机架乐器](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/vst_instruments/vst_instruments_adding_t.html)
- **FL Studio** 的 Wrapper 可以按混音器编号自动映射多路输出，也能逐路改目的通道。本项目提供一次启用全部输出，并直接创建具名通道，后续可改名或汇入分组。将输出接到已有任意通道仍待扩展。 [插件 Wrapper](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm)
- **Ableton Live** 在目标轨的输入处选择音源及其具名输出。独奏这条轨仍能听到对应声音。本项目先从音源启用副输出，接收通道能回到来源，也可独奏。 [单独获取音源输出](https://www.ableton.com/en/live-manual/12/routing-and-i-o/#tapping-individual-outs-from-an-instrument)
- **Logic Pro** 把主立体声留在乐器条上，用 Aux 通道接更多输出，鼓件具体去向由音源内部设置。本项目采用同样的主、副通道区分，并在关闭副输出时保留已经做好的混音设置。 [多输出乐器](https://support.apple.com/en-ca/guide/logicpro/lgcp8e887f45/mac)

## 冻结轨道与就地转音频

- **Cubase Pro** 把冻结和 Render in Place 分开。冻结适合暂时停用处理量高的音源，也可包含插入效果。转音频可选择逐片段或合为一段，还能决定纳入哪些混音处理和尾音。本项目也将两项操作分开，可只冻结音源或连同插入效果一起冻结。转音频可追加尾音并生成对齐的可编辑片段。批量冻结、逐片段输出和烘入整条混音链仍待补。 [冻结选项](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/vst_instruments/vst_instruments_freeze_options_r.html) · [Render in Place](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/rendering_to_audio/rendering_to_audio_render_tracks_r.html)
- **FL Studio** 从 Playlist 合并所选素材或整轨，并可从素材起点或歌曲起点生成 WAV。源片段保留下来并静音，方便回到原来的编配。本项目的整轨转音频默认从首个片段开始并静音源轨，也支持只取所选片段的时间范围或循环范围。 [Playlist](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/playlist.htm)
- **Ableton Live** 的 Bounce to New Track 在插入效果之后、混音推子之前取音，可继续用混音控制编辑新轨。其 Freeze 独立保留可恢复的原始内容。本项目也在推子前取音，把源轨的推子、声像、自动化、发送及分组路由复制给新轨，避免把分组、发送或主输出效果重复算入音频。 [Bounce to Audio](https://www.ableton.com/en/live-manual/12/bounce-to-audio/) · [Track Freeze](https://www.ableton.com/en/live-manual/12/computer-audio-resources-and-strategies/#track-freeze)
- **Logic Pro** 的 Source Only 冻结可让耗时的音源退到后台，插入效果仍能继续调。Pre Fader 还可以一并冻结插入效果。本项目采用这两个冻结位置。转音频时可以保留或静音源轨，缓存缺失时可解冻恢复原始素材。多输出机架可按通道转音频。 [Freeze tracks](https://support.apple.com/en-au/guide/logicpro/lgcpf1cbfd51/10.7/mac/11.0) · [Bounce regions in place](https://support.apple.com/en-in/guide/logicpro/lgcp8ae5826e/mac)

## 循环录音和选段合成

- **Cubase Pro** 在同一条时间线上显示录次。拖过一段就把该遍相应范围带到最前面，还可按网格定位。我们把录次和合成选择分开保存。划选沿用编曲网格，按 Shift 可细调，每次选择都可以撤销。 [Lanes and Takes](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/track_handling/track_handling_lanes_working_with_c.html) · [Assembling Operations](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/track_handling/track_handling_assembling_operations_c.html)
- **FL Studio** 用 Playlist 区间连续捕获音频，每圈写成一段，还能让前面的录音作为下一圈的伴奏。本项目复用编曲的循环标记。继续录相同区间时，音频会追加到原录次组，已选好的合成继续保留。 [Playlist Loop Recording](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/recording_audio.htm)
- **Ableton Live** 将录次和主轨区分开，支持单独试听和把导入素材放到备选录次。我们同样提供独立的试听按钮和添加录次。试听适用于停止编曲播放时，对比原录音的细节。 [Comping](https://www.ableton.com/en/live-manual/12/comping/)
- **Logic Pro** 的 Take Folder 把原始录音和合成集中在一起，Quick Swipe 适合快速拼出一遍主唱。本项目用一个可编辑音频片段容纳多遍原录音，逐段改选，接缝自动交叉淡化。未录完的末遍按实际覆盖范围显示。 [Quick Swipe Comping](https://support.apple.com/guide/logicpro/comping-overview-lgcp317d758e/10.7/mac/11.0)

## MIDI 分圈与实时叠录

- **Cubase Pro** 的 Stacked 把每圈独立保留，Keep Last 在半圈停下时保留上一整遍。我们的分圈模式把这两种行为结合起来，默认听最近完整的演奏，同时保留中途停下的录次供挑选。 [MIDI Record Modes](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/recording/recording_midi_record_modes_r.html)
- **FL Studio** 的 Loop record 和 Blend recorded notes 适合先录底鼓、下一圈再录踩镲。我们的叠录直接复用编曲循环，前几圈通过原轨音源回放，停下来得到可编辑的 MIDI 片段。 [Loop record 与 Blend recorded notes](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/menu_options.htm)
- **Ableton Live** 的 Take Lanes 支持试听 MIDI 并选取小段，Session 叠录让人边听边加音符。我们的录次面板对齐工程拍点，可以拼接不同圈的乐句，再到钢琴卷帘继续编辑。 [Comping](https://www.ableton.com/en/live-manual/12/comping/) · [Overdub Recording MIDI Patterns](https://www.ableton.com/en/live-manual/12/recording-new-clips/#1933-overdub-recording-midi-patterns)
- **Logic Pro** 可以把 MIDI 每圈收进录次文件夹，也可以只合并本次录入的数据。我们的叠录合并条件限定为边界对齐、通道一致的独立片段。遇到共享鼓型、联动和声或录次片段会另建一层，保护原素材和编辑关系。 [Recording settings](https://support.apple.com/nl-be/guide/logicpro/lgcp411dd5c8/mac)

## 区间补录与录前录后播放

- **Cubase Pro** 可让补录点独立于循环定位点，也提供录前与录后播放。我们沿用独立的红色标记，音频和 MIDI 可共用同一个区间。到出点提交，按设定的小节数继续播放，便于听修好的乐句怎样接回原曲。 [Punch In and Punch Out](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/playback/playback_punch_in_and_punch_out_c.html) · [Using Pre-Roll and Post-Roll](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/playback/playback_using_preroll_and_postroll_t.html)
- **FL Studio** 用 Playlist 上的开始、停止录音标记，让定位发生在编曲里。我们把两个边界放到同一条标尺，在顶栏切换模式后可拖动区间和单个边界。录音范围和循环范围分别保留，切换任务时方便回到上一次的位置。 [Toolbar and recording markers](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/toolbar_panels.htm)
- **Ableton Live** 用入点与出点限制 Arrangement 录音范围，MIDI Arrangement Overdub 可以叠入新音符。我们的 MIDI 补录也有叠加方式，新输入留在独立可编辑的片段。它可以和替换方式共享标记，重新录制时容易沿用同一段。 [Recording New Clips](https://www.ableton.com/en/live-manual/12/recording-new-clips/)
- **Logic Pro** 的 Content Punch 在收到演奏的地方换掉原内容，适合修中间一句。我们保留空补录下的原演奏，有输入时把标记范围的新句存为备选录次。单个普通 MIDI 片段可反复试听和选取，跨片段按实际录到的范围裁切。录入时可听原句作参考。 [Replace software instrument recordings](https://support.apple.com/en-sg/guide/logicpro/lgcpb19162bf/mac)

## 跨工程复用音色

- **Cubase Pro** 可以把轨道预设应用到合适的现有轨道，也可以创建新轨。单独保存插入链有利于在人声轨之间迁移处理方式。我们提供同类型轨道载入和新建轨道，并把效果链设为独立的可搜索条目。 [应用轨道预设](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/mediabay/mediabay_applying_track_presets_t.html)
- **FL Studio** 的 Channel Settings 和 Mixer Track State 覆盖单个音源与整条通道的不同保存范围。本项目也把这两种范围分开，让调好的 Serum 和一组混音插入能各自复用。 [Channel Settings](https://www.image-line.com/fl-studio-learning-content/fl-studio-online-manual/html/chansettings.htm) · [Mixer Menu](https://ww2.image-line.com/fl-studio-learning/fl-studio-online-manual/html/mixer_mixermenu.htm)
- **Ableton Live** 可以在设备处直接保存预设，并通过浏览器的 Hot-Swap 换音色。我们在设备旁提供保存和筛选入口。点同款插件预设会在原实例应用，保留原来的编曲和参数曲线。 [Saving Presets 与 Hot-Swapping](https://www.ableton.com/en/live-manual/12/working-with-instruments-and-effects/#2324-hot-swapping-presets)
- **Logic Pro** 将乐器和处理组合成 Library 中可复用的 Patch。我们在轨道检查器或混音台轨道名右键保存设备、推子、声像、极性、时间偏移和发送（按返回轨名称对应，目标工程没有同名返回轨时提示并跳过），跨工程用同一套搜索、收藏和缺失提示。侧链和副输出仍由目标工程负责。 [保存自定义 Patch](https://support.apple.com/en-au/guide/logicpro/lgcpe0e71c76/10.7/mac/11.0)

## 歌曲结构、定位和拍号

- **Cubase Pro** 把单点定位和带起止的 Cycle Marker 分开。后者既能设左右定位器，也能给混音导出指定范围。我们的范围段落直接驱动循环、主混音和分轨导出。导出用提交时的段落名称和边界，方便交付多个版本时核对文件。多标记批量导出和标记交换格式仍待接入。 [Cycle Markers](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/markers/markers_cycle_markers_c.html?contentId=0Fz4M5Zm~8Pp2zS73y8VPw) · [Setting the Locators Using Cycle Markers](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/markers/markers_setting_the_locators_using_cycle_markers_t.html?contentId=rOoQrl9Rdi0IWw6zEZ1fPg)
- **FL Studio** 让 Playlist 标尺承担命名、拖动定位和段落换拍。我们的标记也放在标尺上，支持颜色、拖动吸附和从现有循环保存范围。拍号图提供独立编辑入口，便于分辨临时跳转位置和音乐节拍。Playlist 的演出标记动作及 Pattern 独立拍号有待扩展。 [Playlist Time Markers 与 Time Signatures](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)
- **Ableton Live** 的 Locator 提供上一处、下一处和指定范围的试听。Live 的拍号标记还能在当前小节中间生效，形成短小节。我们支持快捷键跳转和准确的短小节边界，小节吸附、节拍器和补录共同使用该边界。量化触发和编排演奏仍待接入。 [Arrangement View](https://www.ableton.com/en/live-manual/12/arrangement-view/)
- **Logic Pro** 把标记、拍号和速度当成全局轨道，安排标记还可以连同片段与自动化一起移动。我们的标记与拍号在编曲区共用一个入口，方便从全曲结构返回素材编辑。 [Global Changes](https://support.apple.com/guide/logicpro/global-changes-overview-lgcp4eac0ab9/10.7/mac/11.0) · [Edit Arrangement Markers](https://support.apple.com/en-ae/guide/logicpro/lgcpf7c0a3d7/10.7/mac/11.0)

## 速度图和音频的时间基准

- **Cubase Pro** 的速度轨让新点决定从上一点过来是突变还是渐变。轨道的音乐时间基准和线性时间基准决定片段跟随拍点还是秒位置。对使用音乐时间基准的普通音频，变速可只移动起点。我们沿用速度点和两种变化形式，每个点编辑的是到下一点的过渡。普通音频按源速播放，录次合成还保留原秒位置。 [Tempo Track Controls](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/tracks_about/tracks_about_tempo_track_controls_r.html?contentId=YPXkUmxtw3JEJo0KRwTpLw) · [Track Time Base](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/editing_tempo_and_signature/editing_tempo_track_time_base_c.html)
- **FL Studio** 把项目速度放进可复用的 Automation Clip。配合实时 Stretch，音频片段能随速度改变而保持音高。我们先把速度变化集中在一张工程级图里，让录音、播放和导出共享拍点换算。要支持可复用的速度素材，需要定义片段重叠时的优先级以及拉伸行为。 [Tempo Display](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/toolbar_panels.htm) · [Realtime Stretch](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_sampler.htm)
- **Ableton Live** 在主轨编辑 Song Tempo 自动化。开启 Warp 的音频可以跟随工程速度，Arrangement 中的音频也可以用 Warp 标记反过来带动工程速度。我们的速度图接入拍点与秒数查询，Warp 音频可跟随这张速度图。音频驱动工程速度仍待接入。 [Song Tempo Automation](https://www.ableton.com/en/live-manual/12/automation/#2691-automating-the-tempo) · [Warp 与 Tempo Leaders](https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/)
- **Logic Pro** 在全局速度轨编辑曲线，并用 Flex & Follow 逐片段选择是否跟随项目速度、是否按小节或拍对齐。我们的 Warp 也逐片段启用。改拍号会重新划分小节，同一四分音符拍点的实际时间和锚点位置保持一致。 [Tempo 曲线](https://support.apple.com/guide/logicpro/create-tempo-curves-lgcpf7cb8542/mac) · [Flex & Follow](https://support.apple.com/en-my/guide/logicpro/lgcpb7abb9cc/mac)

### Warp 与音频对齐

- **Cubase Pro** 的 Free Warp 适合修正单个字头或鼓点。在事件波形中设标记再拖动，相邻两段分别伸缩。我们也保留可独立编辑的锚点，波形、播放和导出都读取同一份图。编曲中的裁剪、拆分和段落重排继续引用原音频。 [Free Warp](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sample_editor_tempo_matching_audio/sample_editor_tempo_matching_audio_free_warp_c.html)
- **FL Studio** 的 NewTime 把局部 Warp、下拍识别和 Groove 模板放进专用编辑器，适合把外来的鼓循环整理好再放进 Playlist。我们借用专用波形编辑区和已知原速 BPM 的入口。手动与律动生成的锚点留在编曲片段内。下拍检测待接入。 [NewTime](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Newtime.htm)
- **Ableton Live** 区分原音频瞬态和用户确认的 Warp 标记，按鼓组、独奏音色或全混音选择不同模式。我们让上方保留源时间，下方显示工程拍点，拖动时按编曲网格吸附。锚点在速度跳变和渐变中继续落在设定拍上。当前采用一种保音高算法与手动锚点。 [Audio Clips, Tempo, and Warping](https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/)
- **Logic Pro** 的 Flex Time 提供切片、单音、节奏和复音算法，还可以让片段选择跟随策略。切片模式适合鼓类，单音模式适合独奏人声或贝斯。我们先实现逐片段跟随和可撤销的局部拉伸，使用短分析窗保留测试鼓点的起音。后续需要按素材比较多种算法，录次合成目前需先转成普通音频再做 Warp。 [Flex Time 算法](https://support.apple.com/guide/logicpro/flex-time-algorithms-and-parameters-lgcpa77a4a3f/10.7/mac/11.0) · [Flex markers](https://support.apple.com/en-is/guide/logicpro/lgcpdca9f4c5/mac)

## 从段落构建另一种编排

- **Logic Pro** 的 Arrangement Marker 让移动和复制发生在歌曲结构层。整段的素材、定位标记和自动化会一起移动，也可临时解除内容关联。我们保留普通标记编辑，并在同一标记的菜单加入明确的整段命令。移动合上旧位置的空缺，插入副本把后续内容顺延。 [Edit Arrangement Markers](https://support.apple.com/en-ae/guide/logicpro/lgcpf7c0a3d7/10.7/mac/11.0)
- **Ableton Live** 把跨所有轨道的 Cut、Paste 和 Duplicate Time 与普通片段编辑分开，拍号也随时间选区一起移动。它还允许把自动化锁在原时间。我们把范围标记作为跨轨选择，给渐变、自动化和拍号分别保留切口状态。后续可加逐轨的自动化锁定，让只想移动素材的场景更易控制。 [Time Commands](https://www.ableton.com/en/live-manual/12/arrangement-view/) · [Locking Envelopes](https://www.ableton.com/en/live-manual/12/automation/#2692-locking-envelopes-in-automation-lanes)
- **FL Studio** 的 Playlist 区分单纯插入空白与先切开穿过边界的片段再插入。后者适合在持续的人声、鼓循环和自动化中间插一段音乐。我们把切分纳入整段操作，预览会告诉用户涉及多少片段，副本中的录次可以独立选择并复用原音频。 [Playlist Editing](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)

### 播放顺序与可编辑的歌曲版本

- **Cubase Pro** 的 Arranger Chain 让乐手在同一工程保存不同的段落顺序和重复次数，并把试听满意的顺序展开到线性工程。我们让播放顺序引用同一份范围标记，预览逐遍列出顺序和实际时间。可从任一遍开始试听，也可以另存一份含原始音频的工程。 [Arranger Editor](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/arranger_track/arranger_track_arranger_editor_controls_r.html?contentId=bLqDx8mt6hwMuBoF~3oimQ) · [Flatten Options](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/arranger_track/arranger_editor_flattening_options_r.html)
- **FL Studio** 的 Playlist Arrangements 可在同一项目保留多个命名的编曲版本，共享音源、Mixer 和素材，适合做短版、加长版或 DJ 版。我们的方案先共用原工程的素材和混音，确认版本后可独立导出，或把它另存成能继续剪辑的工程。逐片段独立排列可在另存出的时间线上完成。 [Playlist Arrangements](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)
- **Ableton Live** 的 Session View 可以按拍启动多轨组合。我们的保存顺序适合按预定段落做版本，场景网格也可以边听边切换同一工程的各轨素材。两种工作流沿用已有速度、拍号和混音。 [Session View](https://www.ableton.com/en/live-manual/12/session-view/)
- **Logic Pro** 的 Arrangement Marker 适合用命名区块组织整首歌，Live Loops 适合用片段组合产生新编排。本项目可以从保存的顺序生成独立工程，也可以把实时场景演奏写回当前工程的空白区。 [Edit Arrangement Markers](https://support.apple.com/en-ae/guide/logicpro/lgcpf7c0a3d7/10.7/mac/11.0) · [Record a Live Loops performance](https://support.apple.com/guide/logicpro/record-a-live-loops-performance-lgcp1bc339cf/10.7/mac/11.0)

### 场景演奏与写回

- **Cubase Pro** 的 Jump Mode 能为演出指定何时从当前段跳到另一个编排事件。整首歌的结构变化适合保存在播放顺序里。场景网格也用工程拍点排队，不过允许只让某个轨道切到另一段素材，保留其余轨的来源。 [Jump Mode](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/arranger_track/arranger_track_live_mode_t.html)
- **FL Studio** 的 Performance Mode 把 Playlist 划分为触发区，可以调同步方式和重触发行为，再把操作记录到 Playlist。我们的单元能直接复制编曲素材并设置循环或单次播放，乐器轨仍用原来的设备链。逐片段触发模式和控制器映射待接入。 [Playlist in Performance Mode](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist_performance.htm)
- **Ableton Live** 在单轨上择一播放 Session 或 Arrangement，也允许移除空格的停止按钮。我们把场景轨覆盖做进同一播放图。点击单元可只替换一条轨，整行可设为空格延续或停止。启动拍点和捕捉区间取自音频引擎。逐空格停止配置、自动触发下一段和混音自动化捕捉待接入。 [Session View](https://www.ableton.com/en/live-manual/12/session-view/)
- **Logic Pro** 可为单元选循环设置，并把场景演奏落到 Tracks 区。我们的写回会把每次实际播放放成独立时间线片段，保留音频锚点、MIDI 和截断时的源偏移。默认追加，也可指定无重叠的拍点。 [Cell Loop Settings](https://support.apple.com/guide/logicpro/change-loop-settings-for-cells-lgcp9be52ffd/mac) · [Record a Live Loops Performance](https://support.apple.com/guide/logicpro/record-a-live-loops-performance-lgcp1bc339cf/10.7/mac/11.0)

### 和弦轨、音阶提示与声部

- **Cubase Pro** 把和弦事件放在全曲时间线，让轨道按和弦或音阶转换已有素材。Chord Assistant 用前后文帮助挑选和弦。本项目把和弦、转位、指定低音和调号放进歌曲结构，编辑时可直接听目标轨的插件。跟随以生成的 MIDI 声部为单位，和弦和受影响的声部能一次撤销。已有演奏的适配和和弦推荐仍待实现。 [Follow Chord Track](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/chord_functions/chord_functions_using_follow_chord_track_t.html) · [Chord Assistant](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/chord_pads/chord_pads_chord_assistant_c.html)
- **FL Studio** 在钢琴卷帘中用 Stamp 一次落入一组音符，并可把编辑约束到选定音阶。本项目的印章可用固定类型或当前时间线上的和弦，落下后可以逐音编辑。编曲调号在卷帘中用底色提示，原有的手动音阶设置仍可用于画音符。 [Piano Roll](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll.htm)
- **Ableton Live** 把 Chord、Scale 和 Arpeggiator 放在可重排的实时 MIDI 效果链，便于演奏时换和声、音域或节奏。本项目的声部生成器可选铺底、贝斯或上行琶音，预览后写入时间线，能经原轨设备播放、编排和导出。实时 MIDI 效果链与演奏时控制待实现。 [MIDI Effect Reference](https://www.ableton.com/en/live-manual/12/live-midi-effect-reference/)
- **Logic Pro** 区分全局与区域和弦，支持按调号改写的和弦进行组，也可分析区域中的和弦。本项目先保存全曲和弦与调号，让段落复制和播放顺序沿用这些信息。场景副本保存当时的音符。区域覆盖、可移调进行模板和素材分析待实现。 [全局与区域和弦](https://support.apple.com/en-gb/guide/logicpro/lgcp87927044/mac) · [和弦进行组](https://support.apple.com/en-ca/guide/logicpro/lgcp9161bbc3/mac) · [和弦分析](https://support.apple.com/en-ie/guide/logicpro/lgcp4993e80c/mac)

### 采样鼓垫与可复用节奏

- **Cubase Pro** 在下方编辑区把鼓行、格子和参数控制分开，适合快速细调一击的力度或偏移。本项目保留格子上的力度和连打提示，点亮格子即可调整这些属性。概率、随机力度和自动分布步进仍待接入。 [Pattern Editor](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/pattern_editor/pattern_editor_r.html)
- **FL Studio** 将 Pattern 数据与 Playlist 上的实例分开，适合做一处编辑并复用整首歌的主节奏。本项目使用共享节奏库，编曲片段和场景单元可引用同一个节奏，也能只把某个实例另存为变奏。编辑前 AI 可以预览准确的 MIDI，应用时使用同一工程版本。 [Channel Rack](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/channelrack.htm) · [Playlist](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)
- **Ableton Live** 用鼓垫把采样映射到 MIDI 音符，同组鼓垫可互相截断。本项目采用相同的演奏关系，支持原轨试听、替换采样、非破坏性裁剪、声像和移调。工程保存采样副本。逐垫效果链、多个采样层和逐垫独立输出仍待实现。 [Drum Racks](https://www.ableton.com/en/live-manual/12/instrument-drum-and-effect-racks/)
- **Logic Pro** 的行循环长度和单步参数使短镲型、底鼓和切分可以各自变化。本项目按每行长度循环生成原生 MIDI，支持三连音分辨率、摇摆、连打和发音比例。现场捕捉会把演奏写成独立片段。 [Step Sequencer](https://support.apple.com/en-gb/guide/logicpro/lgcp39acefc9/mac)

鼓格可以按住拖过一串格子一次点亮，右键拖过则关闭，和 FL Studio 的通道架、Logic 的步进编辑器一样；一次拖动是一步撤销，拖得再快也不会漏格。镲片常见的一重一轻不用逐格调：「力度型」一键给当前行套用拍位重音（正拍重、反拍中、其余轻）、重轻交替、每拍首下重、渐强、渐弱、人性化或统一力度，思路接近 Ableton Live 12 的力度塑形和 TR 鼓机的重音行，之后仍可用滚轮逐格微调。

### 音频片段的转调、声道、相位与标准化

- **Cubase Pro** 用 Direct Offline Processing 处理音频片段（变调、反转、相位反转、声道翻转、标准化），处理可以随时撤回。我们的处理全部是片段属性：不改原文件，每次修改是一步撤销，复制、分割、保存后都保留。
- **Ableton Live** 在片段上直接提供 Transpose（半音）和 Detune（音分）。我们的转调同样分为半音步进和 ±50 音分微调，保持时长，与 Warp 同时使用时仍对齐拍点。
- **Logic Pro** 和 **FL Studio** 提供左右声道交换、相位反转和标准化。我们的声道选项有立体声、仅左、仅右、单声道和交换（单声道源文件只能用立体声）；标准化只调片段增益，把峰值调到 −0.1 dB。
- **Bitwig Studio** 有片段声像。我们的片段声像先于轨道声像起作用。

这些处理在检查器的「音频片段」一栏，常用的几项也在片段的右键菜单里。编曲区的波形按反转、声道和相位显示，并实时跟随片段增益和淡入淡出。片段中间顶部的小横条就是增益把手（与 Cubase 相同）：上下拖动调增益，按住 Shift 细调，双击恢复 0 dB。

### 界面大小与 Ctrl+滚轮

Cubase、Ableton Live、FL Studio、Logic Pro 和 Bitwig Studio 都让修饰键加滚轮缩放鼠标下的内容（通常是时间轴），界面整体大小则在设置里单独调整，不会被误触改掉。我们关闭了内嵌浏览器自带的 Ctrl+滚轮、Ctrl+加减号网页缩放：编曲区和钢琴卷帘里 Ctrl+滚轮只横向缩放时间轴，其他区域不做反应。界面大小在设置的「界面大小」里选 80%–150%，100% 跟随 Windows 显示缩放，下次启动沿用。

### 波形淡变与音频接缝

- **Cubase Pro** 可选中相邻事件按 X，用等增益或等功率控制接缝的能量变化。本项目沿用选两段后按 X 的入口，窗口先显示预计重叠和两条曲线，应用后整次接缝编辑可撤销。更细的控制点和专门的接缝试听仍待补齐。 [创建交叉淡变](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/fades_crossfades_and_envelopes/fades_crossfades_creating_t.html) · [交叉淡变编辑器](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/fades_crossfades_and_envelopes/fades_crossfades_editor_r.html)
- **FL Studio** 把片段的淡变长度和曲线放在 Playlist 上，手动设置能与自动交叠区分。本项目可在波形上直接拖长度，在检查器填毫秒数并换曲线。交叉淡变由用户应用，便于保留已有手动淡变。可切换的自动交叠和逐片段增益手柄待接入。 [Playlist Audio Clips](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist_audioclip.htm)
- **Ableton Live** 让手柄从波形边缘进入，适合对鼓点或人声快速做局部淡变。本项目在片段上分开放置淡变和裁剪的操作区域，工程速度变化时由引擎换算手柄拍点与淡变毫秒数。拆分时保留同一曲线的两部分。拖过边界直接联动另一段以及图上调曲线弧度仍待实现。 [Audio Clip Fades and Crossfades](https://www.ableton.com/en/live-manual/12/arrangement-view/#audio-clip-fades-and-crossfades)
- **Logic Pro** 的 X-Fade 拖动模式会在重叠区域淡变，区域检查器也可设置时长。我们让两个相接片段使用可用的前后源音频形成重叠，保持已放好的声音在原时间位置。预览与应用在桌面和 AI 上共用同一计算。按范围建立交叉淡变和拖动模式开关待接入。 [Logic 交叉淡变](https://support.apple.com/en-om/guide/logicpro/lgcp9260fa9c/10.7/mac/11.0) · [拖动模式](https://support.apple.com/en-hk/guide/logicpro/lgcpf7c0a2ec/10.7/mac/11.0)

### 音频起音、切片与网格校正

- **Cubase Pro** 的 Hitpoints 允许用阈值和间隔筛掉误检，再从同一组标记建立切片或 Warp 标记。我们用灵敏度、最小间隔和单点选择处理软起音与密集连击，所选标记可用于切片、对齐和提取律动。多轨共享起音参考点仍待接入。 [Hitpoints](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sample_editor_hitpoints/sample_editor_hitpoints_c.html) · [筛选起音](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sample_editor_hitpoints/sample_editor_hitpoints_filters_r.html) · [由起音创建 Warp 标记](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sample_editor_hitpoints/sample_editor_hitpoints_warp_markers_creating_t.html)
- **FL Studio** 的 Slicex 可选择切片密度，还能把区域分配给触发音符。我们的灵敏度可连续调整，按起音切片时，各片段留在原轨并共用原文件，可用现有的移动和复制操作重排。 [Slicex 波形编辑器](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Slicex%20Editor.htm)
- **Ableton Live** 把检测到的瞬态与实际 Warp 锚点分开，可把选定瞬态量化到网格。本项目也先显示可筛选的起音和位置预览，应用时把它们写成可再编辑的锚点。网格校正锁定已有锚点，律动应用允许移动明确选中的内部锚点。素材速度的自动推断待扩展。 [Warp 与瞬态](https://www.ableton.com/en/live-manual/12/audio-clips-tempo-and-warping/)
- **Logic Pro** 把按瞬态切片和 Flex 算法分开，便于对不同素材选择合适的处理。本项目的时间线切片保留原来每一段音频，对齐使用保音高 Warp。检测在后台运行，预览会显示当前工程位置。音频录次合成可以先转成单一片段。按打击乐、人声或整段音乐切换处理算法待接入。 [瞬态标记](https://support.apple.com/nl-nl/guide/logicpro/lgcp21586c87/mac) · [Flex Time 算法与切片](https://support.apple.com/guide/logicpro/flex-time-algorithms-and-parameters-lgcpa77a4a3f/10.7/mac/11.0)

### 切片到鼓组与 MIDI

- **Cubase Pro** 的采样器轨可从切片生成 MIDI 乐句。我们的起音预览直接给出各切片的 MIDI 音符与拍点，生成后可进入钢琴卷帘重排。 [Slicing Samples](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/sampler_track/sampler_track_slicing_t.html)
- **FL Studio** 的 Slicex 把切片区域映射到键盘，并通过钢琴卷帘播放。我们的采样映射从可选音符开始逐半音排列，生成后可试听、换采样、裁剪及调音。 [Slicex](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Slicex.htm)
- **Ableton Live** 可将切片分配到新的 Drum Rack 和 MIDI 片段，并可保留 Warp 时序。我们用后台渲染保留当前 Warp、片段增益和淡变，让音符沿用切片落在工程里的拍点。当前每组最多 32 垫。 [Slice to New MIDI Track](https://www.ableton.com/en/live-manual/12/converting-audio-to-midi/#slice-to-new-midi-track)
- **Logic Pro** 可从 Quick Sampler 的切片建立 Drum Machine Designer 轨和触发 MIDI。我们也在同一次可撤销编辑中生成新鼓轨和 MIDI，成功后打开鼓垫页。工程会管理每个切片的 WAV。 [Quick Sampler](https://support.apple.com/en-gb/102041)

### 工程律动与力度

- **Cubase Pro** 可从 MIDI 或音频 Hitpoints 生成律动，再在量化面板分别调整位置和力度。我们借用软量化的比例设置，预览会标出边界和同音冲突。长度量化和随音符移动控制器仍待接入。 [Groove Quantize](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/quantizing_midi_audio/quantizing_quantizing_panel_options_groove_r.html)
- **FL Studio** 的钢琴卷帘量化器会画出模板网格，提供吸附灵敏度和保留音长的模式。我们把原拍点和目标拍点画在一起，并提供吸附范围。模板使用工程内数据。FL Score 导入和音尾量化待接入。 [Piano roll Quantizer](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/pianoroll_qnt.htm)
- **Ableton Live** 的 Groove Pool 把参考网格、时序和力度分开，并能写入 MIDI 或 Warp。我们将这些设置接到同一份工程模板，可以批量预览多个 MIDI，音频则预览将移动的起音。实时挂载和全局强度待扩展。 [Using Grooves](https://www.ableton.com/en/live-manual/12/using-grooves/)
- **Logic Pro** 可把音频区域的起音用于 MIDI，也可从 MIDI 生成量化模板。我们允许两种素材作参考，周期按拍重复，模板保存独立的偏移和力度数据。工程重开或删除源片段后仍可调用。 [Create groove templates](https://support.apple.com/en-me/guide/logicpro/lgcp3fe6a76e/mac)

### 回溯刚才弹过的 MIDI

- **Cubase Pro** 可按轨找回 MIDI。停止时从当前游标插入，播放时回到原时间位置。我们保留这两种落点，并把循环里的多圈放入可选段的录次。 [Inserting a Retrospective Track Recording](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/recording/recording_recovering_a_track_specific_midi_recording_t.html)
- **FL Studio** 的 Score Logger 可按演奏对象和回看范围取回音符。我们按监听轨显示最近的多段演奏，便于在写入前选中想要的那一句。 [Tools Menu](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/menu_tools.htm)
- **Ableton Live** 的 Capture MIDI 收集已准备或在监听的轨道，空工程可从演奏推算速度。我们先沿用工程速度，预览的目标为编曲时间线。自动推算速度和回溯到场景槽待接入。 [Recording New Clips](https://www.ableton.com/en/live-manual/12/recording-new-clips/)
- **Logic Pro** 的 Capture Recording 可恢复音符和控制事件。我们同样保留踏板等控制信息，并在写入前显示落点和重叠，桌面与 MCP 都使用同一份预览。 [Capture your most recent MIDI performance](https://support.apple.com/en-euro/guide/logicpro/lgcpdc0bf889/mac)

### 同轨对比几套编配

- **Cubase Pro** 在检查器管理同一轨的空白版本和复制版，一起创建的版本可以关联切换。适合让多麦、鼓组或伴奏声部保持成组。本项目把批量切换做成一次可撤销的编辑，并能逐轨回到创建联动版时所用的版本。 [Track Versions Section](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/track_handling/track_handling_trackversions_inspector_section_r.html)
- **FL Studio** 的 Playlist Arrangements 可以复制和合并一整套布局，适合比较曲式，再从另一个编排挑出素材。我们把这个思路放在轨道和联动轨组上，支持预览另一版并把选中的片段按原位置复制到当前版。工程全局曲式仍由段落和播放顺序管理。 [Playlist](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/playlist.htm)
- **Ableton Live** 可以把编配放进多个 Take Lanes，通过同轨试听比较素材，再选段合成。我们分别保留片段录次和整轨版本，切换编配仍走同一个乐器与效果链，原有录次和选段随各自片段一起保存。 [Comping](https://www.ableton.com/en/live-manual/12/comping/)
- **Logic Pro** 可显示、试听和编辑备选轨道区域，并将某些区域拷回当前版。我们先提供备选片段的时间线预览、整版实播切换和勾选复制。直接展开编辑备选区域及将录次展开为轨道版本待接入。 [Use track alternatives](https://support.apple.com/guide/logicpro/use-track-alternatives-lgcp002c4e63/mac)

### 用宏控集中调音色

- **Cubase Pro** 把常用参数放在检查器和 MixConsole 的轨道 Quick Controls 中，可随工程保存，也可接入自动化和硬件控制器。我们采用检查器入口和原生自动化车道，目标先集中在同轨插件。硬件映射和跨轨控制待接入。 [Track Quick Controls](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/track_quick_controls/track_quick_controls_c.html)
- **FL Studio** 的 Patcher 把自定义控制界面和信号连接放在一起，Formula Controller 可以把一个控制信号转成多种变化。我们允许每个绑定分别设范围、反向和起伏速度，映射可从设备参数的右键菜单开始，也可以联动同轨的多个并联支路。自定义公式待接入。 [Patcher](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Patcher.htm)
- **Ableton Live** 的 Rack Macro 可联动多个设备，范围可以反向。Variations 适合保存主歌、副歌或音色设计过程中的旋钮位置。我们将这些能力放在同一条轨的设备面板，桌面和 AI 都可调用位置快照。 [Instrument, Drum and Effect Racks](https://www.ableton.com/en/live-manual/12/instrument-drum-and-effect-racks/)
- **Logic Pro** 的 Smart Controls 允许一对多映射，单个映射可以用缩放曲线处理，映射随 Patch 保存。我们采用独立曲线和轨道音色重绑，加载时按预设设备顺序找到对应的插件参数。独立的歌曲自动化随工程保存。 [Map screen controls](https://support.apple.com/guide/logicpro/map-screen-controls-lgcp076273cd/10.7/mac/11.0) · [Parameter mapping graphs](https://support.apple.com/en-asia/guide/logicpro/lgcp71263293/10.7/mac/11.0)

### 把音色分层或把音频分流

- **Cubase Pro** 的 Direct Routing 可将同一个信号同时送往多个目的地，适合用不同通道分别处理后再汇总。本项目把较小的同轨并联任务放进设备插槽，在共同推子之前汇总，各支路可单独调电平、声像和自动化。多轨共享处理仍沿用发送、返回和分组。 [Direct Routing 的 Summing Mode](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/mixconsole/mixconsole_feeding_signals_to_multiple_destinations_t.html)
- **FL Studio** 的 Patcher 通过 Map 显示设备连线，也可把整套连接做成可复用单元。本项目在机架顶部标出输入、支路数和汇总方向，选中支路即看到串联设备。常用的干声与处理声可用独立支路建立，主链上的设备也可保留原有参数移入。自由接线、额外端口与自定义控制面板仍待实现。 [Patcher 的 Map 与 Surface](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/Patcher.htm)
- **Ableton Live** 的 Audio Effect Rack 和 Instrument Rack 把并联的链放进同一插槽。每条链串联处理后汇总，也可按区域和链选择器切换。本项目采用同轨支路、独奏、自动化和跨支路宏控。新添的效果支路默认静音，可先用独奏试听，避免增加一条干声副本时改变当前混音。音源机架已接入键区、力度区和链选择，效果链选择与嵌套待扩展。 [Instrument, Drum and Effect Racks](https://www.ableton.com/en/live-manual/12/instrument-drum-and-effect-racks/)
- **Logic Pro** 的 Summing Stack 可从主轨的 MIDI 区域同时弹奏子轨音源，并共享总线处理。Patch 适合把这套分层带到别的工程。我们在一条轨的机架中保留同一段 MIDI、各音源窗口与汇总后的效果，可将支路、插件状态和宏映射保存为轨道音色。整套可折叠的子轨层级待接入。 [Track Stacks 概览](https://support.apple.com/nl-nl/guide/logicpro/lgcp9bc4b63d/mac) · [Patches](https://support.apple.com/en-mide/guide/logicpro/lgcp2bc4b02f/10.7/mac/11.0)

### 按键位、力度与链位置演奏

- **Cubase Pro** 的 MIDI Modifiers 可实时筛选音高和力度，也能移调。这样能试听不同响应方式，同时保留原始音符。我们把这些处理放在分层音源前，每层单独筛选并移调，编曲和录入仍使用原始演奏。八度折回和条件变换仍待接入。 [MIDI Modifiers](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/midi_realtime_parameters_and_effects/midi_realtime_parameters_midi_modifiers_section_r.html)
- **FL Studio** 的 Layer 让多个子音源共享演奏，可把它们分到不同键位，也提供轮流触发。我们在同一个分区面板并排显示各支路键位，重叠时可用渐变控制两层收到的力度。同音轮流触发与鼓组映射模板待扩展。 [Layer](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/chansettings_layer.htm)
- **Ableton Live** 的三种区域可共同决定音符进哪条链，边缘渐变和链选择自动化可把分层用于演奏。我们采用同样的三种输入条件，链位置变化作用于之后的音符。原来的发声支路仍收到配对的松键，踏板和通道控制会继续通过。 [Zones](https://www.ableton.com/en/manual/instrument-drum-and-effect-racks/#255-zones)
- **Logic Pro** 的 Velocity Processor 可限制处理的音高区间，并缩放输入力度。我们把范围和边缘力度变化放在音源支路内，让同一段演奏可以同时驱动多个范围，也能随轨道音色复用。独立的通用 MIDI 效果链和从键盘学习端点待接入。 [Velocity Processor](https://support.apple.com/en-ca/guide/logicpro/lgce332342da/mac)

### 用名字标记音源奏法

- **Cubase Pro** 的 Expression Maps 同时支持覆盖一段时间的奏法指示和附在单个音符上的属性。我们采用前一种工作流，在钢琴卷帘中标注切换位置，奏法持续到下一个标记。 [Expression Maps](https://www.steinberg.help/r/cubase-pro/15.0/en/cubase_nuendo/topics/expression_maps/expression_maps_c.html)
- **FL Studio** 的 MIDI Out 可以按通道给插件发 MIDI 消息，钢琴卷帘也可用音符颜色选通道。我们允许每个奏法跟随片段通道，或直接指定某个通道，以便给多音色音源发送指定键位或控制。 [MIDI Out](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/MIDI%20Out.htm)
- **Ableton Live** 可用片段包络向插件发送 CC，也可按片段发送音色切换。我们的 CC 和音色编号映射与键位切换共用一条命名标记行，同一片段内可在多个拍点安排不同切换。 [片段 MIDI CC](https://help.ableton.com/hc/en-us/articles/360010389480-Using-MIDI-CC-in-Live) · [Program Change](https://help.ableton.com/hc/en-us/articles/209070489-Sending-Program-Change-messages-from-Ableton-Live)
- **Logic Pro** 的 Articulation Set Editor 分开管理奏法的名称、ID 和输出。我们也保存稳定的奏法 ID，因此更名或更换输出后，已有片段标记仍然指向同一个奏法。 [Articulation Set Editor](https://support.apple.com/en-mo/guide/logicpro/lgcp33a49091/mac)

同一轨道的音源共用当前映射。每个奏法发送一条控制或音色编号，或一对用于锁存奏法的按键消息。逐音符属性、按住生效的切换键、每个奏法的多条输出和第三方映射文件仍待扩展。使用哪些 MIDI 编号取决于已载入音色的设置。

### 让参数自己动起来（调制器）

- **Cubase Pro 13** 起提供轨道调制器，把 LFO、包络跟随和步进调制作为轨道级来源连到插件参数。我们采用同样的轨道级位置：每条轨最多 8 个，每个最多 32 个目标，目标可以是同轨设备参数或轨道宏。调制叠加在手动值或自动化曲线之上并夹在参数范围内，删除调制器后参数原值逐位不变。
- **Bitwig Studio** 把调制器挂在设备上，拖线即可连接多个参数，深度可正可负。我们采用拖动的双极深度条和旋钮外圈的调制环，播放时可以直接看到参数被推到哪里。调制器之间互相调制暂不支持。
- **Ableton Live** 的 LFO、Shaper 和 Envelope Follower 是独立的 Max for Live 设备。我们把三种来源放进同一个面板，波形、步进格子和包络历史都在一个显示区里编辑，不占设备链插槽。
- **FL Studio** 的 Peak Controller 能用一个通道的音量去控制别处的参数，常用于侧链式“抽吸”。我们的包络跟随可以选其他轨道做侧链源，源轨道静音时输出归零，路由会形成回路时直接拒绝。
- **Logic Pro** 的 Modulator MIDI FX 放在单个音源上。我们的调制器属于轨道，可随轨道音色预设保存；加载到别的工程时，如果侧链源轨道不存在，会退回“跟随本轨”并给出提示。

跟随节拍的 LFO 和步进锁定在歌曲位置，同一拍永远是同一个相位，所以离线导出与实时播放一致；选“每个音符”重启时，按本轨 MIDI 起音重新开始。被宏控制的参数不能直接调制，请调制对应的宏。调制器的速度、相位、起音等数值也出现在自动化车道里。冻结或录音中的轨道不能编辑调制器。

被调制的插件每 256 个采样（48 kHz 下约 5 毫秒）更新一次参数，切分点对齐歌曲时间轴；没有调制器的插件保持原来的 128 采样，旧工程的导出结果逐位不变。极端压力下（20 条轨 × 8 个调制器 × 32 个目标）音频回调时间比不加调制器多约 7%。

### 用和弦板演奏和弦

- **Cubase Pro** 的 Chord Pads 在每条乐器轨上放一排可演奏的和弦格，用 MIDI 键盘的一段键或鼠标触发，带声部进行和扫弦。我们采用同样的位置和触发方式：每条乐器轨 1 到 16 格，默认从 C1（MIDI 36）起每个半音一格，触发区以外的键照常发声，可以左手按和弦、右手弹旋律。和弦板也能把某一格写进和弦轨的当前小节。
- **Logic Pro** 的 Chord Trigger 是乐器前的一个 MIDI 效果，按一个键出一个和弦。我们的和弦板同样是乐器前的 MIDI 处理器，排在琶音器之前，所以和弦可以直接交给琶音器分解成伴奏型。不启用时它不进入音频图，延迟为零。
- **Ableton Live** 的 Chord 效果用固定音程叠加，跟调性无关。我们按调性一键填入顺阶三和弦或七和弦（小调用和声小调的属和弦），每格显示相对调性的级数，调性默认取和弦轨在播放头处的调号。 [MIDI Effect Reference](https://www.ableton.com/en/live-manual/12/live-midi-effect-reference/)
- **FL Studio** 和 **Bitwig Studio** 主要在钢琴卷帘里画和弦或用音符效果器生成。我们把电脑键盘 1–9 也作为触发方式（面板上的“键盘演奏”打开时），没有 MIDI 键盘也能弹。

和弦板只变换实时弹奏的输入，轨道上已有的 MIDI 片段原样播放，避免录下的和弦音碰巧落在触发区时被再次触发。录音时片段里存的是实际发出的和弦音和透传的旋律音，不含触发键；只用鼠标或电脑键盘触发时也会生成录音片段。松开、停止走带、撤销、关闭和弦板、删除乐器或轨道时，正在发声的和弦音都会立即关闭。设置随工程、轨道复制和轨道预设保存，一次修改是一步撤销；冻结的轨道不能编辑或弹奏和弦板。

### 和弦板的作曲助手（灵感）

市面上现成的“下一个和弦”工具大致分三类：**Hooktheory Hookpad** 的 Magic Chord 按大量真实歌曲的统计，列出最常跟在当前和弦后面的选择；**Cubase** 的 Chord Assistant 按声部距离（Proximity）或五度圈（Cadence）排序候选和弦；**Scaler** 按调性、风格给出和弦组和转调路径；**Captain Chords** 之类的插件以套用现成进行为主。Logic、Ableton、FL 和 Bitwig 都没有内置“推荐下一个和弦”的功能。我们把三种思路合在一起，并让每个推荐都说明理由：

- **功能与统计**：按调内级数的常见走向排序（属到主、ii 到 V、vi 到 IV……），附上一句理由，例如“属到主：完全终止”。
- **认得出常见进行**：卡农、王道进行 4536、1564、6415、1645、2-5-1、1-6-2-5、丸之内、安达卢西亚、史诗小调等。前两个和弦对上某个进行时，会把它的下一个和弦排在前面，并标明“沿着「王道进行 4536」”。
- **声部距离**：保留音多、移动小的和弦略微加分（参考 Cubase 的 Proximity）。
- **调外的选择**：借用和弦（iv、♭VI、♭VII、那不勒斯等）、副属与导七（离调）、三全音替代、转调（上移全音、关系调、属调、三度关系）。它们的多少由面板上的 **稳 ↔ 大胆** 滑杆和**风格**（流行、抒情、爵士、R&B、电影、摇滚、古典）决定；风格也会给和弦加颜色，比如爵士用七和弦、R&B 用九和弦、抒情在 I 和 IV 上加九音。

用法：在「弹奏」视图里弹几个格子，推荐的下一个格子会亮起（标“推荐”、2、3），格子下方还有一排“接在 G 后”的建议，点一下试听；不在格子上的建议可以放到选中的格子里。切到「灵感」视图：

- 上方是**草稿**：你弹过的和弦会自动记下来，也可以从推荐里加入；点草稿里的和弦可以试听，并在它后面插入；整段可以试听，⋯ 菜单里可以“放到和弦板”或“写入和弦轨”（从播放头所在小节起，每小节一个）。
- 左边是**下一个和弦**：最推荐的一个放大显示并给出理由，其余按“顺阶 / 借用 / 离调 / 替代 / 转调”分组，每个都有推荐度。单击试听，双击或点 + 加入草稿。
- 右边是**续写**：一次给出几种整段接法：最推荐、稳妥顺阶、借用色彩、离调推进、转调，每种都写明用了什么（含哪个进行、怎么终止、转到什么调）。可以选续写到 4 个或 8 个和弦，“换一批”换一组新的接法，“试听”按工程速度一小节一个和弦播放，“采用”把整段接进草稿。

试听走当前乐器轨的音源，和弦之间自动做声部进行；试听不改工程、不进撤销记录，需要先停止走带。推荐完全在本机按乐理规则计算，同样的输入每次结果相同。

### 乐谱编辑器

**Cubase** 的 Score Editor 和 **Logic Pro** 的乐谱编辑器都把 MIDI 显示成五线谱，用“显示量化”只改记谱方式、不改演奏；**Dorico** 用数字键选时值、方向键按音阶移动音符，打谱速度最快。Ableton、FL 和 Bitwig 没有乐谱视图。我们在底部面板加了「乐谱」：

- **显示**：选中一个 MIDI 片段即可看到它的谱。显示量化默认“自动”，每一拍单独判断直拍还是三连音，演奏时的前后误差会被吸收；也可以固定为 1/8、1/16、1/8 三连等。谱表默认自动：音区在一边就用单个高音或低音谱表，跨两边就用大谱表（按中央 C 分左右手），也可以手动指定。调号取和弦轨或 MIDI 编辑器的调式。切分、跨小节的音会按拍子结构拆开并加连线，同时有长短不同的音时分成两个声部。
- **编辑**：点音符选中并试听，上下拖动或按 ↑↓ 按音阶移动（Shift 半音，Ctrl 八度），←→ 前后移动；按 3–7 改时值（3 = 十六分音符，4 = 八分音符，5 = 四分音符，6 = 二分音符，7 = 全音符），按 . 切换附点，Delete 删除，Ctrl+A 全选。按 N 或点「输入」进入输入工具，鼠标处会显示将要放下的音和位置，单击即放入当前时值的音符。每次修改都写回 MIDI，一步撤销；和弦轨联动或演奏员生成的片段要先转为普通 MIDI 才能编辑。
- **导出**：「导出 MusicXML」按当前显示的写法导出 MusicXML 4.0，可在 MuseScore、Sibelius、Dorico 等打谱软件中打开；保存位置由系统保存窗口选择，系统文件夹除外。

乐谱用 VexFlow（MIT）和 Bravura 字体（SIL OFL）在本地绘制，只在打开这个页签时才载入。

## 融合与验收顺序

| 工作流 | 当前已接通 | 下一步和验收 |
| --- | --- | --- |
| 插件和音色 | VST3 扫描、插入、原厂窗口、工程状态恢复、公开参数、自动化、可复用的设备预设、并联效果链和分层轨道音色、键区与力度渐变、链选择自动化、同轨宏映射及位置快照、命名奏法和片段切换标记 | 补测 Kontakt、Omnisphere 的加载、预设、MIDI 通道、奏法和多输出。继续扩展音色试听、逐音符奏法、效果链切换、嵌套机架、硬件控制和素材依赖管理 |
| 节奏与 MIDI | 时间线、钢琴卷帘、步进共用 MIDI 片段。鼓垫采样、切片生成鼓垫与 MIDI、共享节奏、力度与连打、行循环，以及可批量预览的律动与力度调整 | 逐垫设备链、跨项目复用鼓组音色、概率、实时律动挂载。继续覆盖不同音源的力度与门限响应 |
| 音频编辑与录音 | 非破坏性裁剪、拆分、波形淡变手柄、同轨交叉淡变、片段增益、保音高 Warp、后台起音检测、网格与律动校正、切片、音频循环录次、试听、划选及接缝淡化、音频补录和录前录后播放 | 按素材选择 Warp 算法、自动和多轨交叉淡变、普通录音倒数、录入期间的独立监听、同组多麦选段。用实体设备与长时录音验收 |
| MIDI 录音 | 短循环分圈、实时叠录、按标记补录与叠加、补录追加到同一录次组、原轨试听和范围选取、停止及播放中的输入回溯、撤销重做、MCP | 跨次循环录音追加到原组、录入量化设置、补测实体键盘和踏板 |
| 混音与交付 | 插入链、推子、声像、静音独奏、电平、嵌套分组、推子前后发送、发送自动化、外部侧链、音源多输出、冻结、转音频、整段混音和对齐的分轨 WAV；48 kHz 托管实时与离线 PDC 稳定路径验收，含可隔离路径 | 修复播放中切换延迟的过渡错位与丢脉冲。补齐多轨同时冻结、侧链取样位置和主流采样器的多输出兼容性。继续验收实体驱动、其他采样率/块大小、商业插件延迟报告及连续有声切换听感 |
| 创作视图 | 线性时间线、定位点、整段移动和复制、播放顺序、另存可编辑版本、混合拍号和速度渐变、场景网格、按拍启动和演奏写回 | 片段级触发策略、外部控制器、向场景槽回溯 MIDI。扩大实时性能验收 |
| 编配比较 | 音频和乐器轨版本、复制或新建空白、同轨实播、多轨联动切换、挑选片段复制、保存重开和 MCP | 展开编辑备选片段、把录次展开为版本、比较多套工程级曲式和自动化 |
| 和声 | 和弦轨、调号、原轨试听、联动铺底与贝斯及琶音、MIDI 印章、和弦与调内音高亮、AI 预览和编辑 | 和弦推荐、分析已有素材、适配已录演奏、按调号变换的和弦进行模板 |
| 工程与 AI | 本地工程、资源复制、撤销重做、结构化 MCP、桌面与 AI 共享音色库 | 增加恢复、缺失素材定位、批量预览与原子应用。用界面和 AI 各走一遍同一制作任务，核对结果、保存恢复和版本冲突 |

当前已经在真实 Windows 窗口验证 Serum 1 自动打开、在插件内换预设及重新打开。步进格写入后实际用 Serum 渲染，项目重开后核对了音色参数。片段增益和淡入淡出在导出的 WAV 中测量验证。设备与完整工作流仍按 [验证记录](../verification/README.md) 逐项覆盖。
