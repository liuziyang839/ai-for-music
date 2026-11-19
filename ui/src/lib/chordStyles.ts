import { chordStatCoverage } from "./chordStats.coverage";

type Color = "triads" | "sevenths" | "ninths" | "add9" | "sus" | "power" | "sixths" | "cadence" | "dominants";
type Taste = readonly [diatonic: number, borrowed: number, secondary: number, substitute: number, modulation: number];
type Rule = {
  color: Color;
  taste: Taste;
  /** Major and minor phrases, whose characteristic chords are also available as individual candidates. */
  major: readonly [name: string, chords: string];
  minor: readonly [name: string, chords: string];
};
type Examples = readonly [string, string] | readonly [string, string, string];

function entry<I extends string>(id: I, label: string, tip: string, examples: Examples,
  color: Color, taste: Taste, major: Rule["major"], minor: Rule["minor"]) {
  return { id, label, tip, examples, rules: { color, taste, major, minor } };
}

const catalog = [
  { id: "pop", label: "流行", styles: [
    entry("pop", "欧美流行", "顺阶三和弦连接主、属与关系小调，副歌常从 IV 或 vi 打开。", ["Taylor Swift", "Adele"], "triads", [1,.5,.45,.1,.4], ["流行下属转回", "I ii IV V I"], ["小调流行下属", "i VI iv VII i"]),
    entry("ballad", "华语流行／抒情", "4536、1645 与卡农骨架上常用转位低音和主、下属加九。", ["周杰伦", "孙燕姿", "王菲"], "add9", [1,.7,.6,.15,.5], ["华语抒情级进低音", "I V/7 vi I/5 IV I/3 ii V"], ["抒情小调半音下行", "i i7/♭7 IV/6 VI V7 i"]),
    entry("cantopop", "粤语流行", "顺阶转位配合 V/vi 与小下属，连接主歌和副歌时常延长终止。", ["陈奕迅", "张学友"], "add9", [1,.8,.75,.12,.55], ["粤语抒情转位", "I V/7 vi III7/#5 IV iv I"], ["粤语小调副属", "i VII/2 III VI iiø7 V7 i"]),
    entry("jpop", "J-pop／动漫流行", "大七下属接 III7 推向 vi，接着用调内与借用和弦延长回转。", ["宇多田光", "YOASOBI"], "sevenths", [1,.75,.9,.2,.55], ["日系下属与副属", "IVmaj7 V iii7 III7 vi7 ii7 V7"], ["日系小调转回", "VImaj7 VII7 IIImaj7 iiø7 V7 i"]),
    entry("city_pop", "City pop", "大九和弦与连续 ii–V 交替，借用小下属可接后门终止。", ["竹内玛莉亚", "山下达郎"], "ninths", [1,.86,.93,.68,.5], ["城市流行下属回旋", "IVmaj9 III7 vi9 ii9 ♭VII7 Imaj9"], ["城市流行小调转回", "i9 VImaj9 iiø7 V9 i9"]),
    entry("kpop", "K-pop", "副歌在明亮大调和关系小调间切换，用 sus 和弦与副属标出段落。", ["Red Velvet", "NewJeans"], "sus", [1,.72,.72,.2,.58], ["K-pop 副歌提升", "IVadd9 V vi III7 IV I"], ["K-pop 小调悬停", "i VI III VII IV i"]),
    entry("synthpop", "合成器流行／新浪潮", "用挂留、加九和共同音维持合成器声部，常配自然小调三和弦。", ["Depeche Mode", "New Order"], "sus", [1,.85,.35,.08,.35], ["新浪潮混合利底亚", "Isus2 ♭VII IVadd9 Vsus4"], ["合成器小调共同音", "i VImaj7 VII IIIadd9 iv"]),
    entry("indie_pop", "独立流行／卧室流行", "加九、小下属与半音低音给短小调内进行加入色彩。", ["Clairo", "beabadoobee"], "add9", [1,.88,.5,.25,.4], ["卧室流行小下属", "Imaj7 iii7 IVadd9 iv6 I"], ["卧室流行小调变格", "i7 IV6 iv7 IIImaj7"]),
  ] },
  { id: "rock", label: "摇滚", styles: [
    entry("rock", "经典／迷幻摇滚", "开放三和弦、混合利底亚 ♭VII 与布鲁斯属七交替，迷幻段落可用利底亚 II 和持续低音。", ["Led Zeppelin", "The Beatles", "The Doors"], "triads", [.95,1,.35,.05,.4], ["经典摇滚混合利底亚", "I ♭VII IV I"], ["经典摇滚小调回落", "i VII IV i"]),
    entry("art_rock", "艺术摇滚／前卫", "调式混合、三度中音关系、平行挂留与加九构成非功能色彩。", ["Radiohead", "Pink Floyd", "King Crimson"], "add9", [.85,1.35,.9,.28,.65], ["艺术摇滚大三度中音", "I III IV iv"], ["艺术摇滚多利亚", "i VII IV i"]),
    entry("alt_rock", "另类／独立／垃圾摇滚", "借用 ♭III 和 ♭VI 与大三和弦错接，垃圾摇滚另常平移强力和弦。", ["Pixies", "The Strokes", "Nirvana"], "triads", [.95,1.15,.42,.1,.4], ["另类摇滚大三和弦错接", "I ♭III IV ♭VI I"], ["独立摇滚小调转亮", "i III VII IV"]),
    entry("britpop", "英伦摇滚", "开放和弦的共同音贯穿加九、♭VII 和小下属，转位低音连接句尾。", ["Oasis", "Blur"], "add9", [1,1,.48,.11,.45], ["英伦开放和弦", "Iadd9 V/7 vi IVadd9 ♭VII IV"], ["英伦小调副歌", "i VIadd9 III VII V7"]),
    entry("shoegaze", "自赏／梦幻流行", "加九、平行挂留和持续低音弱化清晰终止，也可延长大七色彩。", ["Slowdive", "My Bloody Valentine", "Cocteau Twins"], "sus", [.85,1.1,.24,.16,.36], ["梦幻流行挂留平移", "Isus2 IVsus2 ♭VIadd9 ♭VIIsus2"], ["自赏小调持续低音", "i VImaj7/1 IVsus2/1 VIIadd9"]),
    entry("post_rock", "后摇／数学摇滚", "持续低音与开放加九积累张力，多利亚的大 IV 提供调式变化。", ["Explosions in the Sky", "toe"], "add9", [.93,1.12,.3,.12,.4], ["后摇踏板平移", "Iadd9 IVsus2/1 ii7/1 ♭VIIadd9"], ["后摇多利亚展开", "i IVadd9/1 VImaj7 VIIadd9"]),
    entry("punk", "朋克／流行朋克／情绪", "以强力和弦和直截的三和弦为主，情绪朋克也常保留空弦共同音。", ["Ramones", "Green Day", "My Chemical Romance"], "power", [1,.86,.2,.05,.3], ["朋克主下属冲刺", "I5 IV5 ♭VII5 V5"], ["情绪朋克小调冲刺", "i5 III5 VI5 VII5"]),
    entry("metal", "金属／前卫金属", "以小调主音为踏板，加入弗里几亚 ♭II、减五度和强力和弦平移。", ["Black Sabbath", "Dream Theater"], "power", [.9,1.24,.31,.08,.38], ["金属减五度踏板", "I5 ♭II5/1 ♭V5/1 IV5"], ["弗里几亚金属", "i5 ♭II5 i5 VII5 VI5 V5"]),
  ] },
  { id: "soul", label: "R&B／灵魂", styles: [
    entry("soul", "经典灵魂／Motown", "I6、小下属与次属七配合唱句，常把低音写成分步回归。", ["Marvin Gaye", "The Supremes"], "sixths", [1,.83,.89,.35,.48], ["Motown 小下属转回", "I6 I7 IV6 iv6 I"], ["经典灵魂小调转大", "i7 IV7 VII7 III6"]),
    entry("funk_disco", "放克／迪斯科", "静态属九与小七在节奏切分中交替，多利亚 IV9 是常见色彩。", ["James Brown", "Chic"], "dominants", [1,.88,.6,.4,.38], ["放克属九切换", "I9 IV9 I9 ♭VII9"], ["迪斯科多利亚", "i7 IV9 i7 VII6"]),
    entry("rnb", "当代 R&B", "大九、小九和借用小下属与丸之内式下属推进交替。", ["Alicia Keys", "SZA"], "ninths", [.95,.9,.8,.55,.45], ["当代 R&B 的 v–I", "IVmaj9 III7 vi9 v7 I7"], ["现代 R&B 小调转回", "i9 VImaj9 iv9 Vsus4"]),
    entry("neosoul", "Neo-soul", "大九、小九、挂留与平行色彩在短句中连接。", ["D’Angelo", "Erykah Badu"], "ninths", [.95,1,.85,.65,.45], ["Neo-soul 平行大九", "Imaj9 ♭IIImaj9 IVmaj9 ♭VImaj9"], ["Neo-soul 小九连接", "i9 iv9 IImaj9 V9"]),
    entry("gospel", "福音", "V/IV、升四级减七与变格终止给唱句搭建级进低音。", ["Kirk Franklin", "The Clark Sisters"], "triads", [1,.8,1,.4,.65], ["福音减七与转位", "I I7 IV #iv°7 I/5 V7 I"], ["小调福音变格", "i i7 IV7 iv6 I"]),
  ] },
  { id: "jazz", label: "爵士", styles: [
    entry("jazz", "爵士综合", "七和弦、ii–V–I、副属和三全音替代构成功能转回。", ["Autumn Leaves", "All the Things You Are"], "sevenths", [.9,.7,1,1,.6], ["爵士副属转回", "Imaj7 VI7 ii7 V7"], ["爵士小调属链", "i7 IV7 VII7 IIImaj7"]),
    entry("swing", "摇摆／比波普", "属七解决、Rhythm Changes 桥段与五度循环推进即兴框架。", ["Charlie Parker", "Count Basie"], "sevenths", [.95,.7,1,1,.6], ["摇摆副属循环", "III7 VI7 II7 V7 Imaj7"], ["比波普小调阻碍", "iiø7 V7 VImaj7 V7 i7"]),
    entry("ballad_jazz", "爵士抒情", "大七、小六、后门终止与半音低音延长乐句。", ["Bill Evans", "My Funny Valentine"], "sevenths", [1,.9,.8,.8,.55], ["爵士抒情后门", "IVmaj7 iv6 ♭VII7 Imaj7"], ["爵士抒情小调线条", "i i7/♭7 IV7/6 VImaj7 V7"]),
    entry("waltz", "爵士华尔兹", "三拍中用七和弦推过小节，常用大小调终止和小六落点。", ["Waltz for Debby", "Someday My Prince Will Come"], "sevenths", [1,.75,.9,.7,.55], ["爵士华尔兹转回", "Imaj7 III7 IVmaj7 VI7 ii7 V7"], ["华尔兹小调转回", "i6 iv7 iiø7 V7 i6"]),
    entry("jazz_fusion", "爵士融合", "多利亚属九、持续低音、平行七和弦和调式并置替代长功能链。", ["Weather Report", "Herbie Hancock"], "ninths", [.89,1.07,.73,.74,.51], ["爵士融合平行大七", "Imaj7 ♭IIImaj7 IImaj7 IVmaj7"], ["融合多利亚持续音", "i9 IV9/1 ii7/1 i9"]),
    entry("smooth_jazz", "Smooth jazz", "大九和小九构成柔和主色，副属及后门终止把旋律拉回主音。", ["Grover Washington Jr.", "George Benson"], "ninths", [1,.82,.82,.65,.45], ["柔顺爵士回旋", "Imaj9 vi9 ii9 V9"], ["柔顺爵士小调属九", "i9 VImaj9 iiø7 V9"]),
    entry("modal_jazz", "调式爵士", "在多利亚、利底亚等调式停留，用平行小七或大七作分区。", ["So What", "Maiden Voyage"], "sevenths", [.85,1.19,.43,.43,.45], ["调式爵士利底亚", "Imaj7 II/1 VII7/1 II/1"], ["调式爵士多利亚", "i7 ♭ii7 i7 IV7"]),
  ] },
  { id: "electronic", label: "电子", styles: [
    entry("house", "House／Disco house", "小七、属九或大六构成持续的律动循环，常见多利亚 IV9。", ["Frankie Knuckles", "Daft Punk"], "sevenths", [1,.92,.48,.2,.3], ["House 迪斯科和声", "I6 IVmaj7 ii7 ♭VII7"], ["House 多利亚", "i7 IV9 VIImaj7 IV9"]),
    entry("edm", "EDM／Future bass", "明亮大九和挂留跨越 vi 与 IV，段落顶点多回到清楚的调内骨架。", ["Flume", "Illenium"], "add9", [1,.78,.4,.1,.6], ["Future bass 上行展开", "vi7 IVmaj9 Iadd9 Vsus4"], ["EDM 小调副歌", "i VImaj7 IIIadd9 VII"]),
    entry("lofi", "Lo-fi／Chillhop", "大七、小七和九度铺在缓慢律动上，以 ii–V 或小下属回转。", ["Nujabes", "Jinsang"], "ninths", [1,.97,.66,.55,.34], ["Chillhop 后门", "Imaj7 iii7 iv7 ♭VII7 Imaj9"], ["Chillhop 小调平移", "i9 VImaj7 iv9 VII7"]),
    entry("ambient", "氛围／Downtempo", "加九、挂留、踏板音及缓慢平行移位淡化属到主的拉力。", ["Brian Eno", "Boards of Canada"], "sus", [.87,1.12,.23,.1,.31], ["氛围平行加九", "Iadd9 ♭IIIadd9 IVadd9 IIadd9"], ["氛围小调主音踏板", "i VImaj7/1 iv7/1 IIadd9/1"]),
  ] },
  { id: "hiphop", label: "嘻哈", styles: [
    entry("trap", "Trap／暗黑", "小调主音、♭II 和减和弦围绕低音踏板，常用短动机维持紧张感。", ["Metro Boomin", "21 Savage"], "triads", [.92,1.16,.39,.09,.28], ["Trap 半音计划", "vi ♭VI vi III7"], ["暗黑弗里几亚", "i ♭II VI ii°"]),
    entry("boom_bap", "爵士嘻哈／Boom bap", "从爵士采样语汇取大七和小七，常把后门终止切成短句。", ["A Tribe Called Quest", "Gang Starr"], "sevenths", [1,.91,.62,.5,.3], ["Boom bap 采样回转", "Imaj7 ♭IIImaj7 ii7 V7"], ["爵士嘻哈小调", "i7 iv7 VII7 IIImaj7"]),
    entry("east_coast", "东海岸／硬核嘻哈", "反复的小调短句可叠小七、降二级和变格和声维持阴暗重心。", ["Nas", "Wu-Tang Clan"], "triads", [.93,1.12,.42,.16,.32], ["东岸半音中音", "I ♭III vi iv"], ["东岸小调短句", "i7 ♭IImaj7 iv VI"]),
    entry("west_coast", "西海岸／G-funk", "多利亚小七和属九交替，上声部常保留放克式共同音。", ["Dr. Dre", "Warren G"], "dominants", [.96,1.03,.48,.31,.31], ["G-funk 变格循环", "I9 IV9 iv7 I6"], ["G-funk 多利亚律动", "i7 IV9 VII7 iv7"]),
  ] },
  { id: "roots", label: "民谣／乡村／布鲁斯", styles: [
    entry("folk", "民谣", "开放三和弦、挂留与踏板低音保留民间调式的轮廓。", ["Joni Mitchell", "Nick Drake"], "sus", [1,.86,.4,.08,.4], ["民谣调式回转", "I IVsus2 ♭VII I"], ["民谣多利亚", "i VII IV i"]),
    entry("country", "乡村", "I、IV、V 与属七支撑叙事，转位可把 I 级进连到 IV 或 vi。", ["Dolly Parton", "Johnny Cash"], "triads", [1,.57,.83,.1,.42], ["乡村级进低音", "I I/3 IV ♯iv°7 I/5 V7 I"], ["乡村小调借亮", "i iv V7 I"]),
    entry("bluegrass", "蓝草", "主、下属和属三和弦构成骨架，II7 接 V7 是常见转回。", ["Bill Monroe", "Flatt & Scruggs"], "triads", [1,.51,.93,.07,.36], ["蓝草双属转回", "I IV I II7 V7 I"], ["蓝草小调终止", "i VII VI V7 i"]),
    entry("blues", "布鲁斯", "I7、IV7、V7 组织十二小节，快速换 IV 与属七转回常见。", ["Muddy Waters", "B.B. King"], "dominants", [1,.9,.93,.35,.28], ["布鲁斯快速换 IV", "I7 IV7 I7 I7 IV7 IV7 I7 I7 V7 IV7 I7 V7"], ["小调布鲁斯转回", "i7 iv7 i7 VI7 V7 i7"]),
  ] },
  { id: "world", label: "拉丁／世界", styles: [
    entry("bossa", "波萨诺瓦", "用大七、小七和柔和 ii–V 连接切分乐句，也常用小下属后门。", ["Antônio Carlos Jobim", "João Gilberto"], "sevenths", [1,.8,.9,.65,.45], ["波萨诺瓦副属回归", "Imaj7 iii7 VI7 ii7 V7 Imaj7"], ["波萨小调转回", "i6 IV7 iiø7 V7 i6"]),
    entry("salsa", "萨尔萨", "蒙图诺经常围绕主、下属和属七，副属强化句末动势。", ["Celia Cruz", "Rubén Blades"], "sevenths", [1,.73,.95,.32,.41], ["萨尔萨蒙图诺", "I6 IV6 ii7 V7"], ["萨尔萨小调呼应", "i7 iv7 V7 i7"]),
    entry("reggae", "雷鬼", "三和弦与小七常沿混合利底亚或多利亚摆动，重心由低音稳定。", ["Bob Marley", "Toots and the Maytals"], "triads", [1,.91,.39,.09,.3], ["雷鬼混合利底亚", "I ♭VII IV I"], ["雷鬼多利亚", "i7 IV i7 VII"]),
    entry("reggaeton", "Reggaeton", "以自然小调与关系大调的三和弦支撑反复律动，终止常保持开放。", ["Bad Bunny", "Daddy Yankee"], "triads", [1,.84,.47,.1,.28], ["Reggaeton 关系大小调", "vi ii IV I"], ["Reggaeton 自然小调", "i VI III VII"]),
  ] },
  { id: "screen", label: "影视游戏", styles: [
    entry("film", "史诗电影配乐", "小调中音、借用 ♭VI 与三度关系扩展场景色彩。", ["Hans Zimmer", "Howard Shore"], "add9", [.85,1,.5,.2,.9], ["电影大调中音", "Iadd9 ♭VI ♭III ♭VII"], ["电影小调铺陈", "i VI III VII"]),
    entry("game", "游戏音乐", "♭VI–♭VII–I、调式混合和加九为探索或关卡切换提供辨识度。", ["近藤浩治", "植松伸夫"], "add9", [.92,1.15,.58,.24,.56], ["游戏的混合调式终止", "Iadd9 ♭VI ♭VII I"], ["游戏多利亚探索", "i IV VImaj7 V7"]),
    entry("anime_score", "动漫配乐", "大七下属与次属联系戏剧性转位，踏板音强化主题发展。", ["久石让", "菅野洋子"], "add9", [.94,.98,.86,.24,.64], ["动画主题下属上行", "IVmaj7 V/4 III7 vi IVadd9 I"], ["动画小调与持续音", "i VImaj7/1 IIIadd9 VII V7"]),
    entry("ambient_score", "氛围配乐", "用低音踏板、持续挂留和半音中音转换衔接镜头与空间。", ["Ryuichi Sakamoto", "Hildur Guðnadóttir"], "sus", [.87,1.09,.39,.14,.55], ["氛围配乐同低音移位", "Iadd9 ♭IIImaj7/1 IVsus2/1 ♭VImaj7/1"], ["悬疑半音踏板", "i ♭II/1 VImaj7/1 V7"]),
  ] },
  { id: "classical", label: "古典", styles: [
    entry("classical", "古典综合", "正格、变格与阻碍终止构成句法，转位与那不勒斯和弦预备属。", ["莫扎特", "贝多芬"], "cadence", [1,.55,.9,.15,.6], ["古典正格终止", "I IV ii/4 I/5 V7 I"], ["古典那不勒斯终止", "i ♭II/4 i/5 V7 i"]),
    entry("baroque", "巴洛克", "数字低音式转位与五度模进推进句法，小调常以皮卡第三度收束。", ["J. S. 巴赫", "亨德尔"], "cadence", [1,.62,.93,.12,.56], ["巴洛克五度模进", "I IV vii° iii vi ii V7 I"], ["巴洛克皮卡终止", "i iv iiø7 V7 I"]),
    entry("classicism", "古典主义", "主属分区、终止四六和正格终止清楚标出周期句。", ["海顿", "莫扎特"], "cadence", [1,.52,.96,.1,.59], ["古典主义终止四六", "I ii/4 I/5 V7 I"], ["古典主义小调终止四六", "i iv/6 i/5 V7 i"]),
    entry("romantic", "浪漫派", "半音中音、减七、增三和弦和声部转位延缓回主。", ["肖邦", "舒曼"], "cadence", [.95,1.03,1,.27,.73], ["浪漫派半音中音", "I ♭III ♭VI #iv°7 I/5 V7 I"], ["浪漫派增三和阻碍", "i III+ VI iiø7 V7 VI"]),
    entry("impressionism", "印象派／现代调式", "全音色彩、挂留、大六和加九可平行移位，终止不必诉诸属七。", ["德彪西", "拉威尔"], "sixths", [.83,1.26,.33,.31,.43], ["印象派加九平移", "Iadd9 IIadd9 IIIadd9 ♯IVadd9"], ["现代调式全音平移", "i II+ III+ ♭V+ VI6"]),
  ] },
] as const;

export type StyleId = (typeof catalog)[number]["styles"][number]["id"];
export type StyleFamilyId = (typeof catalog)[number]["id"];
export type Style = { id: StyleId; label: string; tip: string; examples: readonly string[]; ruleOnly?: boolean };

export const STYLE_FAMILIES: { id: StyleFamilyId; label: string; styles: Style[] }[] = catalog.map(({ id, label, styles }) => ({
  id, label,
  styles: styles.map(({ id, label, tip, examples }) => ({
    id, label, tip, examples, ...(chordStatCoverage[id] ? {} : { ruleOnly: true }),
  })),
}));

export const STYLES = STYLE_FAMILIES.flatMap(({ styles }) => styles);

export const styleFamilyById = new Map<StyleId, StyleFamilyId>();
export const styleRules = new Map<StyleId, Rule>();
for (const family of catalog) {
  for (const { id, rules } of family.styles) {
    styleFamilyById.set(id, family.id);
    styleRules.set(id, rules);
  }
}
