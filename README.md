# 勃艮第城堡

中文本地桌游，支持 2 至 4 人。可以独自对战 AI、多人在同一台设备轮流操作，或混合真人与 AI。首次打开进入双人标准局的选址环节，AI 难度为中级。右上角「新对局」可以更改人数、难度、庄园和扩展包。

## 启动

需要 Node.js 18 或更新版本，以及支持 C++17 的 GCC 或 Clang。原生引擎默认使用 `-O3`，不启用 `-ffast-math`。macOS 可使用 Xcode Command Line Tools。项目没有 npm 第三方依赖。

```sh
npm run dev
```

打开 [本机棋桌](http://127.0.0.1:5173/)。第一次启动会编译 C++，后续只在源码变更后重编。自选端口可用 `npm run dev -- --port 5174`。浏览器经本地 Node 服务调用原生引擎，游戏运行期间需要保持服务开启。所有美术随项目提供。

```sh
npm run build
npm test
```

## Linux 上用 Docker 部署

安装 Docker 和 Compose 插件后，在项目根目录执行以下命令。镜像构建时会编译 C++ 引擎，宿主机无需安装 Node.js 或编译器。

```sh
docker compose up -d --build --wait
```

如果下载编译器较慢，可先执行 `docker compose build --build-arg ALPINE_MIRROR=https://mirrors.aliyun.com/alpine`，再用 `docker compose up -d --no-build --pull never --wait` 启动。

用浏览器访问 `http://服务器地址:8080/`。默认对外开放 8080 端口，服务没有登录验证。可在 `compose.yaml` 同目录的 `.env` 中修改 `GAME_PORT`。如果由宿主机上的反向代理转发，建议仅监听本机，例如使用下面的配置。

```dotenv
GAME_BIND=127.0.0.1
GAME_PORT=8212
```

反向代理挂在子路径时需要保留入口末尾的斜杠，并在转发时去掉前缀。下面的 Caddy 配置同时转发页面、图片和游戏接口。

```caddyfile
redir /boardgame/burgundy /boardgame/burgundy/ 308
handle_path /boardgame/burgundy/* {
    reverse_proxy 127.0.0.1:8212
}
```

磁盘或内存有限时，可以在开发机上为目标架构构建镜像。下面以 x86_64 Linux 为例，ARM64 服务器改用 `linux/arm64`。

```sh
docker build --platform linux/amd64 -t burgundy-keep:local .
docker save burgundy-keep:local | gzip > burgundy-keep.tar.gz
```

将压缩包和 `compose.yaml` 放到服务器同一目录，按需创建 `.env`，然后运行以下命令。

```sh
docker load -i burgundy-keep.tar.gz
docker compose up -d --no-build --pull never --wait
```

如需保留多个版本，可给镜像打不同的标签，并在 `.env` 中设置 `GAME_IMAGE=burgundy-keep:版本号`。更新或回退时选定已导入的镜像，再执行上面的启动命令。用 `docker compose ps` 查看健康状态，`docker compose logs --tail 50 game` 查看日志，`docker compose down` 停止服务。

存档保存在当前浏览器中，无需挂载数据卷。更换设备、浏览器、域名、协议或端口后，原存档不会自动同步。

## 如何开始

双人宽屏下，在各自领地标题旁选骰，在底部行动栏选择和确认操作，公共货仓在两张地图中间。三至四人宽屏局的行动栏在当前领地旁。窗口较窄时行动栏在顶部，手机上在底部。手机上地图、预备区和公共货仓同屏展示，双人局可从顶部切换领地和对手。

1. 选骰子，再点货仓里的六角地块。同点货仓有酒红边，调点拿取所需的工人数标在仓名旁。如果三个预备槽都已占用，先选要替换的旧地块。核对后点「确认拿取」，地块进入预备区。
2. 点预备地块和地图上的目标格，再点「确认建造」。绿色勾号表示可直接建造，数字标记表示所需工人数。建船后，在装船面板选择货仓和装法。核对各仓取走与留下的货物、装船后库存，再点「确认装船」。知识 5 允许从相邻两仓一起装货。
3. 卖货时，直接点自己持有的货物，或用行动栏的「出售货物」。核对整叠数量、收益和调点花费后点「确认出售」。每回合还可花 2 银币从黑市购买一块地块，点「确认购买」后才付费。确认前可点「取消」或按 Esc 回到选择。
4. 双人桌面棋局同时展示双方领地，三至四人局可点玩家条切换查看。点顶部「回看」查看最近行动。双人宽屏下点领地底部的「记录」，其他布局点最近行动旁的轮次，可查看该玩家的完整记录。点已售货物可查每次出售的轮次、货号、数量和收益。手中余货仍在地图下方。公共货仓上方常显本轮白骰。双人宽屏局的船轨在阶段状态条上，手机上则在白骰旁按下轮顺位从左到右显示各玩家的船和格数。点白骰可查看本阶段投货、完整船轨、本轮行动顺序和颜色奖励。
   「行动建议」会针对当前局面搜索一步，点击后才执行。
5. 行动后自动保存在当前浏览器。刷新会恢复相同的骰子、公共供给和待结算效果。「行动记录 → 逐步回看」能检查每一步之后的领地与资源。

## 预览与操作设置

- 手机和平板把货物放在仓号旁。多种货物合并显示总数，例如「货×4」。点货物可以查看各仓货号和数量。装船时点「装货」选择该仓的装法。
- 起重机、装船、奖励选地块、选择支付方式等操作会打开选项面板。点「看棋桌」可以收起面板，点行动栏的「展开」回到原来的选择。
- 货仓上方的「货物点数」按顺序显示本阶段 5 轮公开的货物牌点数，酒红色标出本轮。点轮次或白骰可查看五张货物牌及本轮投货仓号。白骰和玩家骰只在每轮开始时揭晓，白骰决定本轮货物进入几号仓。
- 悬停、键盘聚焦或长按货仓地块查看规则。手机和平板也可以点公共货仓上方的「查看地块效果」，连续点选货仓、黑市、预备区和已建地块查看效果，查看时对手演示会暂停，点「退出查看」恢复操作。取得地块前，地图预演扣除拿取成本后的立即建造机会，两骰都可用时按每格最低工人成本显示。点击预测格可查看使用哪颗骰子。虚线圈仅表示同点。
- 建造预览显示即时得分、工人和银币收益、额外行动，不预支后续奖励、阶段末或终局结算。
- 桌面可以从货仓拖到预备区，或从预备区拖到落点。松开只预览，不会直接执行。按 1 / 2 选骰，Enter 确认，Esc 或右键取消。「操作设置」可开启双击同一目标快速确认。
- 「撤销一步」（Ctrl / ⌘ + Z）只在本轮最后一步为真人行动时可用，不跨轮、不跳过 AI 操作。「撤回本轮」仍会在确认后将所有玩家恢复到本轮掷骰与投货之后。
- 状态栏显示全局轮次和阶段内进度。双人宽屏局的对手行动清单放在顶部状态栏，其他布局放在领地旁。点「详情」查看完整记录。AI 行动时可暂停、单步推进或继续自动。
- 点「分数明细」或双人领地上的得分，查看已得分、逐步记录及按当前库存和知识试算的加分。终局表按名次列出实际得分，包含最后一次矿山收入。
- 对手行动前，行动栏和棋盘用相同的编号预告路线，例如「6 点 → 6 号仓 → 预备 2」。实线框标出当前位置，箭头指向下一处。结算时在行动栏显示得分和资源变化，可暂停逐步查看。
- 标准速度先提示对手回合 1.5 秒，随后依次预告路线（0.8 秒）、选骰（0.95 秒）、选择地块或资源（1.55 秒）、执行（1.5 秒）和结算（1.7 秒）。免骰行动跳过选骰。观赏速度依次为 2 秒、1.4 秒、1.6 秒、2.9 秒、2.5 秒、4.1 秒。快速（0.2 秒间隔）和极速（无额外等待）跳过演示。四档都保留对手行动清单，不改变搜索预算。
- 点击清单中的任一步，在行动前的棋盘上查看当时的骰子、来源和落点。点击「返回对局」或按 Esc 恢复现场，也会保留正在确认的操作。

## 规则范围

默认采用 1 号庄园。「新对局 → 公国版图」提供 9 张基础图和 9 张扩展图，包括 Spielbox 10a–10h 号和德国锦标赛 14 号。可以共用一张扩展图，或选择「自选」为每位玩家分别指定版图。确定先后手后，按顺位依次选择自己的起始城堡，全部确认后才展示第一轮骰子与货仓。版图地形和骰点参考 [Yucata 庄园图册](https://www.yucata.de/en/Rules/CastlesOfBurgundy2#ch_13)。

「板块扩展包」默认关闭。勾选后同时加入新六角片和白城堡，适用于所有版图，设置会和棋谱一起保存。新对局不加入客栈，旧存档按原来的板块配置继续。规则参考 [Ravensburger 扩展规则](https://product-files.ravensburger.cloud/manuals/664462.pdf)。

- **新六角片**加入顺位同格优先的知识 27、用银币换工人的知识 28，以及起重机和鹅。起重机放置时任选建筑效果，终局可另选一种建筑参与计分。鹅自动重计同牧场分数最高的一种牲畜，后续放入牲畜时也计鹅的分数。
- **白城堡**加入 8 座白城堡与知识 29。在城镇建造白城堡时，立即按本轮白骰点数额外行动，可用工人调点。知识 29 在终局为每座白城堡计 4 分。

五阶段各五轮，每位玩家共用 50 次基础骰行动。引擎处理 164 枚地块的分池、不同人数的货仓与黑市补给、工人循环调点、三格预备区、三类货物上限、船只顺位、牧场重复计分、8 种建筑、26 种知识、连锁行动、区域完成与颜色竞速奖励。终局结算余货、银币、工人与知识，同分先比较空格数，空格较多者优先，再比较行动轨后位。基础游戏之外的葡萄园、贸易路线、盾牌和 Châteauma 等扩展另属其他玩法。

基础规则参考[经典版原版规则书](https://www.brettspiele-report.de/images/d/die_burgen_von_burgund/Spielanleitung_Die_Burgen_von_Burgund.pdf)。

**知识 6** 采用[典藏版规则书第 11 页](https://awakenrealms.com/images/download/CoB/CoB_Rulebook_285x210mm%20%5B28%20pages%5D.pdf#page=11)的规则。建好后每回合一次，可花 2 名工人从 1 至 6 号货仓购买一块米色建筑，放入预备区。该能力不消耗骰子，与花 2 银币从黑市购买的次数分开计算。浏览器旧存档用 `classicSteps` 记录按旧规则回放的步数，续玩时使用新规则。

调用 `POST /api/game` 时，板块扩展包对应 `"expansions": {"tiles":true, "whiteCastles":true, "inns":false}`。缺省项按关闭处理。版图编号 `maps` 中的 1–9 对应基础图，10–17 对应 10a–10h，18 对应 14 号图，显示名称见返回值 `boardLabels`。原生桥接在行动历史后支持 `2 模块位掩码 各席版图 各席起点`。为兼容旧存档，保留新六角片、白城堡、客栈的独立位值 1、2、4。新对局使用 0 或 3。旧棋谱的 0 和 1 两种格式仍可使用。

## 板块美术

扩展包的起重机、鹅、白城堡和知识 27–29 取自提供的典藏版说明书截图，按基础版的 144 × 166 像素规格裁取为 WebP，保存在 `web/assets/tiles/`。开局预览、棋桌、预备区和回放共用这些牌面。同批导出的客栈牌面仅供旧存档使用。

六种方形货物牌取自典藏版规则书第 2 页的组件图，保留原画和骰点，保存在 `web/assets/goods/`。公共货仓、玩家库存和阶段供给使用同一套牌面。

基础版使用 49 种板块面，包括 8 种建筑、26 种知识、12 种牲畜数量组合和城堡、船只、矿山。图像取自 Awaken Realms 与 Ravensburger 发布的《The Castles of Burgundy: Special Edition》规则书。城堡采用典藏版的酒红色，第四类牲畜显示为山羊。3 只绵羊直接取自整块示例，其余牲畜使用同一规则书中的动物与草地，按相应数量重新排布。知识 6 直接使用典藏版的工人和建筑图标，知识 15、26 仍按经典版分值标记。棋桌横幅使用另一幅原创城堡山谷插画。[典藏版规则书，第 2、7–9、11–13 页](https://awakenrealms.com/images/download/CoB/CoB_Rulebook_285x210mm%20%5B28%20pages%5D.pdf)

<details>
<summary>横幅插画的生成信息</summary>

使用内置 ImageGen，项目文件为 `web/assets/valley.webp`。生成提示如下。

> Use case: illustration-story. Wide landscape plate for an artisanal medieval French board-game table. A fine detailed hand-colored antique etching of a French Burgundian château with round turrets and red conical roofs rising on a riverbank hillside in the right third, a small stone bridge and a patchwork of luminous vineyards in foreground left. High oblique panoramic perspective, winding serpentine blue-green river, miniature cypress and broadleaf trees, pale blue ridgelines receding in the distance, ochre warm sky. A finely crafted offset-printed vintage travel illustration, crisp engraved contour line hatching, delicate grain on cream paper, faded sage and bronze, straw gold and brick-red accents, pale parchment highlights. Full bleed panorama, exceptionally wide horizontal composition suitable for cropping to 2.8:1 in an in-game board header, dominant castle visible in middle band. No text, letters, frame, logo, UI or border.

</details>

## 引擎与搜索

- `cpp/data.cpp` 定义版图、地块分池、货仓组合及板块说明。
- `cpp/game.cpp` 枚举合法动作并推进状态。网页上的选择、AI 搜索和逐步回看均经这套规则校验。
- 网页只提供**入门、中级、高级**三档。入门在局面估分上加入随机扰动，中级比较本回合的候选走法，高级使用信息集蒙特卡洛树搜索（ISMCTS）。高级 AI 和「行动建议」每步搜索预算默认为 2 秒，只有一个可选动作或提前解出终局时可立即返回。用 `npm run dev -- --deep-5s` 启动可试用[双人 5 秒分层深搜](#长线规划与搜索深度)。
- 双人高级和双人「行动建议」统一使用 **CatBoost 区域增强版**，基础图、扩展图、同图、异图和各板块设置共用一套权重。它在通用能力版 B 的 125 列特征上增加 18 列区域特征。三至四人高级沿用 V1。所有难度的「行动建议」都使用当前人数对应的高级策略。
- 载入旧存档时保留棋盘、开局和行动历史。原来的「困难」「价值模型」「价值模型＋搜索」统一为高级，旧存档中选择的搜索版本不再影响下一步。
- 搜索保留桌面上已经公开的骰子、货仓和本阶段的五件货物，重新抽样未揭晓的骰子和袋中顺序。同一条行动路线在出现相同公开结果时共享搜索统计，揭晓不同骰面或新市场时分支。搜索先尝试启发式评分较高的动作，随后逐步扩大候选范围。
- `cpp/bridge.cpp` 按种子、版图设置和行动序列重建局面，输出公开状态。模型权重随本地 C++ 引擎编译，游戏可离线运行。
- `tests/native.cpp` 核对边界规则、搜索的信息隔离和 21 场完整比赛。`tests/bridge.mjs` 验证提示不改变棋局、行动序列可还原、自选开局和全部板块图片。

参考 Jaipur 的规则与搜索分层、种子复现、合法动作索引和本地存档设计。本项目通过本地原生进程运行 C++。

### 双人搜索版本

| 版本 | 选招方式 |
| --- | --- |
| V1 | 每次模拟推演到自己下个回合结束，树外逐步选择启发式首选。 |
| V2 | 推演到下一整轮结束，让不同顺位的候选在相同进度下比较。根节点用束搜索保留最多 6 条本回合路线，优先尝试最佳组合的首步，其他合法动作仍可展开。树外遇到完整的新回合时保留 2 条路线，连同购买、建筑奖励和额外行动一起比较。 |
| V3 | 在 V2 的基础上，按模拟轮次刚揭晓的骰子和市场，估计先手争夺同一块地的收益、颜色奖励、知识的后续得分和预备区地块的建造成本。终局只看实际结算。 |
| v0.4 | 在 V3 的树搜索之后，让双方按快速策略再走两轮。平均第二轮和第四轮结束时的预估分差，若能走到终局则只用实际分差。每次模拟更耗时，相同时间内能探索的分支也会减少。 |
| v0.5（实验） | 沿用 v0.4 的四轮估分，整回合选招时也考虑区域连接成本。把最后约三分之一的时间用于比较最多四个候选，每组使用相同的骰子与补货。 |
| v0.6（实验） | 沿用 v0.4 的搜索，只调整树外快速选招对预备区的估值。地块暂无落点时，检查能否先铺一块地将它接入庄园。 |
| v0.7（实验） | 沿用 v0.4 的估值和四轮推演，逐步增加每条走法的随机样本数，均衡复用下一轮的公开骰子和市场。 |
| v0.8（实验） | 在 v0.4 逐动作加深版上，估算计分知识在后续卖货、收集动物、建造和完成颜色时还能带来多少分。终局按实际结算。 |
| v0.9（实验） | 在相同的推演长度下，估计先手、船和资源的后续收益，让未完成区域共用剩余铺设次数。计分知识的新增预期收益按 v0.8 的 55% 计。 |
| CatBoost 区域增强版（双人高级默认） | 在 v0.9 的推演基础上，用 143 列特征和 600 棵深度为 4 的树修正手工估值，合并等价动作，并在接近终局时复核胜率。 |

网页默认的双人高级与行动建议每步共用 2 秒预算。四个线程在一棵树上选择和回传，各自使用独立的模拟局面。根节点与下层节点依访问次数逐步开放候选，未结束的模拟带有临时扣分以减少线程重复探索。第 24 轮后手剩一颗骰子且没有待处理奖励时仍走原复核流程，第 25 轮仍优先精算。三人、四人、其他难度与显式实验配置沿用各自的搜索。

[共享树实验记录与后续对照基线](docs/duel-shared-tree-2026-12-24.md)汇总了 108 个不同开局的换座结果。四线程只在同一次选招中共享搜索树，每个真实动作重新建树。独立四树合并、跨步继承子树和推演宽度 6 均未纳入默认策略。后续实验请分开统计新种子、重复开局和提前停止的赛程。

在命令行中用 `--duel-shared --budget-ms 2000` 复现双人高级的配置。加上 `--search-stats` 后，进入共享树的决策会报告 `perWorker`（各线程模拟数）与 `collisions`（另一线程正在构建同一分支时转入推演的次数）。线程调度会影响选招。省略 `--duel-shared` 可保留单线程对照，固定次数实验的模拟上限由四个线程共享。

普通构建使用 `-O3 -pthread`。如已安装 Clang 和匹配的 llvm-profdata，可用 `node scripts/build.mjs --pgo positions.in` 生成本机优化版。输入为每行一个双人高级局面，格式同原生引擎标准输入，例如 `2 97530001 1 2 0 1 6 6 18 2`。建议覆盖多张地图和不同轮次。构建先按每个局面 768 次模拟采集执行数据，成功后替换本机 `build/burgundy`。修改引擎源码后需要重新执行 PGO 构建。

双人高级的区域增强版沿用以下选招规则。在早期的[基础版每步 2 秒的 72 局换座赛](docs/duel-advanced-2s-2026-12-17.md)中，新版对原版 35 胜 37 负，场均领先 1.31 分，尚未测到稳定的胜率提升。

- **库存和卡牌**。估算后续收益时，双方已铺满对应地形的库存不再贡献分值。暂未连通的地块和可跨地形铺设的客栈仍按原方式估值。实际库存、市场供给和弃牌规则保持不变。
- **购买前检查**。若对手已铺满对应地形，且搜索计划买后立刻用下一次领取替掉该板块，AI 会检查能否直接领取，保留 2 银币。推演到结算且未做胜率复核时，也会考虑访问至少 64 次、预估落后不超过 1 分的第二选择。对手仍有空格时保留抢牌机会。
- **搜索去重**。同仓同款板块、预备区同款板块和同款弃牌只搜索一次。不同货仓、动物数量、落点、骰子点数或工人费用仍分别计算。网页操作和旧存档沿用完整的合法动作列表，`--search-stats` 中的 `rootMoves` 表示搜索实际区分的选择数。

v0.4 评估未完成区域时，从全部已建格出发计算最短连接距离，把中途需铺的格数加上区内空格数，估算还要建几次。剩余轮数偏少或公开信息能推断的同色地块数量上限不足时，降低未完工区域的估值。先手、补货和组合收益通过实际模拟双方行动体现。没有为具体地图、起点或知识编号新增优先级。

v0.5 在前 21 轮把搜索分为两步。首先让最多 12 个候选依次试走最多 8 组相同的随机场景，再按原有树搜索分配余下的初选时间。然后按访问次数选出最多四个候选，初选平均分差各折算为 12 次样本。复核时每组随机场景都让所有入选动作各走一次，按累计分差选招。时间到时只用完整的组，如果一组都没完成就保留初选结果。第 22 轮起四轮推演已覆盖终局，直接沿用 v0.4。两版都在估值时用 `endPoints` 计算已满足条件的知识分，后续建造、卖货等行动会更新该项。计分知识没有独立推演或额外加权。

v0.6 只看已有库存和公开市场。若中间地块已在预备区，未来落点按直接落点估值的 2/3 计。若还要从市场拿取中间地块，按 1/2 计。折扣依据通常需要的拿取和铺设次数，保留原有等待值作为下限。多块地仍需避开相同的目标格和同城重名建筑。此改动只影响模拟时双方的整回合规划和逐步贪心，根节点、树内排序、叶节点评分与结算沿用 v0.4。

双人局按实际顺位标出推荐起点，AI 在基础图上按先后手选址，在扩展图上按地形选址。真人玩家可以点击版图上的任意红色城堡格，也可以在列表中选择。刷新会恢复选址进度。

第一版选址策略按 [Oli Helm 汇总的 BGA 高手选址率](https://www.youtube.com/watch?v=y3i2xqCJHQ0&t=56s)，固定选用相应庄园和初始顺位下最常用的起点。下表使用界面格号，经典版 2 号对应 BGA 10 号。确定先手后直接查表，不读取骰子或供给，也不额外抽随机数。存档保留实际格号。

| 庄园 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 先手 | 19 | 22 | 33 | 24 | 32 | 19 | 35 | 32 | 35 |
| 后手 | 19 | 22 | 33 | 14 | 32 | 3 | 35 | 6 | 21 |

V2 至 v0.9 以及 CatBoost 在第 25 轮直接用 Alpha-Beta 求解最终分差，同分按游戏破平顺序处理。若用完本步时间预算的 80% 仍无法证明最优走法，就用余下时间运行 ISMCTS。求解期间同一玩家的连续动作保持相同的最大化或最小化方向。第 24 轮的模拟会走到双方完成第 25 轮结算。

双人中级在第 25 轮最后一位玩家行动时也会尝试精确求解，最多分配 30 毫秒，超时沿用中级选招。双人高级保留分差目标，在胜负已定时仍尽量扩大领先或缩小落后。四轮推演能走到终局时省去中途估值，按最终排名处理同分。

双人高级默认在**第 24 轮后手只剩一颗骰子且没有待处理奖励**时，给胜率复核预留最多 20% 的时间。初选预计分差在 ±8 分内、前两名估分相差不超过 1 分且第二名已访问至少 64 次时，才复核两条路线，否则继续原搜索。双方用同一批新骰局精算末轮，最多比较 256 对。固定次数预算至少为 640 时才启用，每对计入 2 次模拟。至少完成 64 对、净增胜率达到 1 个百分点且净增胜局数大于胜负不同的样本对数平方根的 2.5 倍才改选。样本不足时保留分差初选。

[残局优化与换座实验](docs/duel-endgame-2026-12-17.md)记录了第 22 至 25 轮的改动。双人高级 CatBoost 可另加 `--duel-endgame`，在快速推演最后一位玩家的完整末轮时，额外比较不买板块和先招工的路线。默认关闭。`--search-stats` 中的 `lastTurnChecks` 和 `lastTurnImprovements` 分别统计补算过的模拟次数、补算让末轮后手得到更好结算结果的模拟次数。

[第五阶段对测](docs/duel-phase-five-2026-12-17.md)比较两个独立开关值。`--duel-finale margin` 从第 21 轮就推演到结算，按分差搜索。`--duel-finale wins` 在此基础上留出时间，用同一批新骰局复核前两名的胜率。均仅用于双人高级 CatBoost，不能与 `--duel-endgame` 或 `--duel-horizon` 同用。默认关闭。

原生调用可以向 `choose_action` 的第四个参数传入 `DuelSearch::V1` 至 `DuelSearch::V0_9` 或 `DuelSearch::CatBoost`，命令行用 `--duel-search v1|v2|v3|v0.4|v0.5|v0.6|v0.7|v0.8|v0.9|catboost`。该选项只影响双人高级档。默认使用 `catboost`（也可写作 `catboost120`）。单独传入旧版专用参数 `--duel-deep`、`--duel-deeper` 或 `--duel-turns` 时沿用 v0.4。双人自选开局可在桥接输入的起点数组中使用 `-2` 请求高手选址，`-1` 保留原来的默认选择。显式传入的格号从 0 开始。已有模型实验的原版搜索对手、教师和价值估计基准仍使用 V1。

## 双人终局分差树模型

当前模型从 2,429 盘通用能力 B 自对局中取 1,963 盘拟合、242 盘早停、224 盘测试。训练与实战都过滤已满颜色的预备区板块。新增的[区域特征](cpp/region_features.hpp)衡量剩余区域、可达性和公开市场补齐机会等。权重随程序编译，无需在运行游戏时安装 Python。

每步 2 秒、36 个开局换座时，区域版[对原版 B](docs/duel-region-2s-2026-12-20.md)为 47 胜 25 负。[对训练样本和库存处理一致的复训 B](docs/duel-region-vs-aligned-2s-2026-12-20.md)为 40 胜 32 负，场均领先 1.24 分，配对胜率的 95% 区间为 45.8% 至 65.3%。该结果尚不能确认在所有地图上都有稳定优势。

[建筑与知识的通用能力实验](docs/duel-abilities-2026-12-17.md)用相同的历史棋谱重训 F120、通用能力版和混合版。双方每步 2 秒换座实测，通用能力版对 F120 为 41 胜 31 负，场均领先 2.25 分，达到实测棋力不下降的目标。报告包含未见板块和版图的留出测试、逐盘结果与记分牌命令。实验可执行文件与网页引擎分开保存。

[CatBoost 特征、训练流程和误差](docs/duel-tree-value-2026-12-15.md) 说明了怎样用换座赛棋谱修正长线手工估值。模型在小轮开始时给出预估终局分差，正数表示座位 0 领先。默认推演 2 轮和 4 轮后的估值各占一半。推演到终局时直接用实分。当前实战用[区域增强版权重](cpp/region_weights.hpp)。

[双方每步 2 秒的 76 局换座赛](docs/duel-tree-2s-2026-12-16.md)中，CatBoost 对 v0.9 手工长线规划 44 胜 32 负，场均领先 7.07 分。详见[双方行动占比、占格和高手统计对照](docs/duel-tree-actions-2026-12-16.md)。可用下列命令复跑。

```sh
node scripts/duel-series.mjs --match catboost-vs-v0.9 --dir build/tree-repeat-2s --first-seed 210001 --games 76 --budget-ms 2000 --jobs 10
```

重新训练、离线分析及导出需要 Python 3、NumPy、CatBoost 1.2.8 和 C++17。

```sh
python3 scripts/duel_tree.py train --dir build/value-tree/new build/plan-768 build/depth-1024
python3 scripts/duel_tree.py predict --dir build/value-tree/new --round 6 build/plan-768/game-001.json
python3 scripts/export-duel-tree.py build/value-tree/new build/value-tree/new/duel_tree_weights.hpp
```

上面的示例针对历史 F120。当前区域增强版可从已训练的 143 列模型导出。更新权重时需要核对 `tests/native.cpp` 中的独立参考值并执行 `npm test`。

```sh
python3 scripts/export-duel-tree.py --region build/ability-12h-20261219/analysis/layout cpp/region_weights.hpp
```

离线对照用的原版 B 可用 `python3 scripts/export-duel-tree.py --ability build/abilities-20261217/b cpp/ability_weights.hpp` 从对应实验结果导出。

`train` 接受一个或多个 `duel-series` 棋谱目录。使用不同种子的一组新棋谱可通过 `evaluate --dir 模型目录 --output 新结果目录 棋谱目录` 评估。既有实验使用的 2 秒比赛种子 210001–210038 整体留出。以上命令中的棋谱目录由下方「长线规划与搜索深度」中的命令生成。

## 双人价值模型

保留以下两种双人模型供命令行复现实验，分别对应原生引擎的等级 3 和 4。

- **价值模型**与中级档一样，取最多五个不同的候选走法，在同一个抽样局面中推演到自己这回合结束。回合末采用模型校正值的一半来比较终局分差。这样可以一起考虑两颗骰子和建筑引发的连锁动作。
- **价值模型＋搜索**沿用 V1 的 1 秒信息集搜索，在推演停止时用模型估算终局分差。真正到达终局时按规则结算，包括同分破平。

引擎先为每位玩家估算局面价值，把可用骰子、工人、库存和待结算的连锁动作折算成分数。一个含 32 个隐藏单元的小网络根据公开的阶段进度、庄园扩展、区域完成情况、知识和预备地块，学习如何修正这个估分。双方共用一组权重，两席估分相减就是预测终局分差。

训练使用完整双人对局的最终得分和分差，还从同一局面生成多个候选动作，让模型学习中级档或搜索教师更倾向的走法。生成训练局、选择最佳权重和最终评估各用一组独立种子。

重新训练需要 Python 3、NumPy、PyTorch 和 C++17 编译器。运行 `python3 scripts/train-value.py` 会在 `build/value-training/` 生成数据、候选权重和报告。发布版的权重位于 `cpp/value_weights.hpp`，训练配置与留出集误差见 `cpp/value_training.json`。

长跑实验使用 `scripts/run-value-job.py`。新目录会从零初始化价值网络，并从新开局生成训练数据。使用同一目录和参数重启可接续本次作业。以下配置使用物理 GPU 2，要求 Python 环境含支持 CUDA 的 PyTorch 和 SwanLab，并已配置 SwanLab 登录。

```sh
CUDA_VISIBLE_DEVICES=2 python3 scripts/run-value-job.py \
  --run-dir runs/value-scratch-12h --name value-scratch-12h \
  --hours 12 --interval-hours 2 --games 100 --time-ms 100 --device cuda:0
```

每两小时保存一次权重，由独立评测进程把快速模型与原版 100ms MCTS 在固定的 50 个开局上各换座一次。12 小时共有 6 个训练快照，另有 0 小时的初始化对照和一份滚动恢复点。SwanLab 记录训练损失、验证误差、胜率、双方得分、分差和 25 轮走势。各场棋谱和轮次得分保存在对应检查点的 `arena/games/`。

当前权重使用 4,096 局训练，另外各用 512 局选择权重和测试。在测试集上，预测终局分差的平均绝对误差从手工估值的 14.70 分降至 13.65 分。下表的实战使用另外的种子，两席均采用标准 1 号庄园，每个开局交换座位各打一场。

| 对阵 | 开局种子 | 模型胜负 | 模型与对手的场均分 | 模型与对手超过 200 分的局数 |
| --- | --- | ---: | ---: | ---: |
| 价值模型 对 中级 | 921001–921064 | 74 胜 54 负 | 179.97 / 175.56 | 10 / 6 |
| 快速价值模型 对 原版 V1，每步 1 秒 MCTS | 6000100–6000109 | 7 胜 13 负 | 166.80 / 180.00 | 0 / 3 |
| 价值模型＋搜索 对 V1，双方每步 96 次模拟 | 917001–917016 | 17 胜 15 负 | 169.25 / 165.84 | 1 / 0 |
| 价值模型＋搜索 对 V1，双方每步 1 秒 | 923001–923002 | 1 胜 3 负 | 159.75 / 168.75 | 0 / 0 |

## 双人 AI 对测

[2026 年 12 月双人搜索实验报告](docs/duel-search-2026-12-14.md) 汇总了版本对测、每步预算、九项得分和城堡选址的结果。

[双人 v0.4 搜索提速与树深](docs/duel-search-speed-2026-12-15.md) 对比了 75 个旧局面在固定模拟次数和每步 1 秒下的表现。

[逐动作加深搜索的 CPU 开销与两盘 2 秒自对局](docs/duel-deeper-cpu-2026-12-15.md) 记录了九张地图的预处理、147 个固定局面回归和两盘完整对局的调用栈分析。

[双人搜索深度实验](docs/duel-horizon-2026-12-15.md) 分开测试了树内轮数上限、推演到当前阶段结束、固定六轮和 v0.7 的随机抽样。

[双人整回合搜索实验](docs/duel-turns-2026-12-15.md) 在相同的 75 个局面上，按完成的玩家回合数比较逐动作和整回合两种搜索树。

[双人真人同图统计](docs/duel-human-opponents-2026-12-15.md) 按对手赛前等级分比较高手的终局得分，并核对同一名高手在同一张图上的表现。

用 `--search-stats` 查看单步搜索的吞吐和树深。以下命令以种子 135 的双人开局为例，只计算建议。要固定工作量，可将 `--budget-ms 1000` 换成 `--fixed-simulations 2048`。

```sh
npm run build
echo '2 135 1 2 0 0' | build/burgundy --duel-search catboost --budget-ms 1000 --search-stats \
  | node -p "JSON.parse(require('node:fs').readFileSync(0, 'utf8')).searchStats"
```

`elapsedUs` 只计选招耗时，单位为微秒。`simulations` 是完成的模拟次数。`treeActions / simulations` 是平均树深，`maxTreeDepth` 是最深路径。根动作和树内强制动作各算一步，树外模拟不计。`opponentPaths` 和 `nextRoundPaths` 分别统计树内至少选过一次对手动作、至少选过一次后续轮动作的模拟次数。强制行动或终局直接求解可能使模拟次数为零，此时不计算比例。

双人高级档 v0.4、v0.8、v0.9 和 CatBoost 可额外指定 `--duel-horizon tree4`、`--duel-horizon phase` 或 `--duel-horizon six`。三种实验都允许树搜索延伸至推演终点，终点分别为第 4 小轮、至少 4 小轮且走完当前阶段、第 6 小轮。计入当前小轮，若提前终局则按实分计算。原版 v0.4 默认两轮树搜索加两轮快速推演。v0.4 加深版、v0.8、v0.9 和 CatBoost 默认允许在树内走满四轮。

双人高级档 v0.4 可加 `--duel-turns`，让树中双方每次选择一个玩家回合的完整走法。可与 `--duel-horizon tree4` 合用。每个节点用宽度 6 的束搜索生成候选，必要时还会保留首次推演走过的方案。命令行仍返回首步，开启统计后 `turnPlan` 给出整套方案的逐步合法动作索引。回合中途开始搜索时只规划剩余动作。默认仍按单个动作搜索。

两种搜索都用 `turnDepthCounts[d]` 统计在树内走完 d 个玩家回合的模拟次数。`nextRoundTurnDepthCounts` 只计算起始小轮之后完成的回合，`opponentTurnPaths` 统计走完至少一个对手回合的模拟次数。两人各行动一回合算一个小轮。自动结束回合不会多计一次动作。

双人高级档 v0.4 可选 `--duel-deep`，沿用逐动作搜索，允许树内进入第 3、4 小轮。合并同一玩家新掷两颗骰子顺序互换的结果，保持根节点的候选范围，降低内部节点引入新动作的速度。该选项与 `--duel-turns` 互斥。用 `branchingDecisions / simulations` 计算排除单选节点的平均决策深度。

双人高级档 v0.4 还可选 `--duel-deeper`，允许在同一条路径上重复搜索部分已抽到的骰子和市场组合，每四次抽样至少保留一次独立抽样。每次复用只固定这一次公开结果，后续随机性重新采样。三个选项 `--duel-deeper`、`--duel-deep` 和 `--duel-turns` 只能选一个。详见[逐动作搜索与随机结果复用实验](docs/duel-deeper-2026-12-15.md)。

`nextRoundDepthCounts[d]` 统计离开当前小轮后又在树里走了 d 步的模拟次数。其中下一轮第一步为强制动作、首次尝试自主动作的次数分别见 `nextRoundForced` 和 `nextRoundNewMoves`。`thirdRoundPaths` 统计树内进入第 3 小轮的次数。`treePhaseEnds` 和 `simulatedPhaseEnds` 分别统计在树内走完当前阶段、包含快速推演后走完当前阶段的次数。

`rootMoves` 与 `rootVisited` 分别是根节点去重后的候选数、至少访问一次的候选数。`reusedReveals` 统计整条路径上主动复用公开结果的总次数，可能超过模拟数。`firstReplays` 只统计进入下一小轮时的复用。`nextRoundTurnDepthCounts` 下标至少为 2 的计数之和表示在树内走完下一小轮的次数，其中双方都曾在试过至少两种走法的节点重选已有走法的次数见 `nextRoundCompared`。

运行 `npm run monitor`，打开[实时记分牌](http://127.0.0.1:5174/)。新比赛默认对比 v0.4 和 V3，双方每步各有 1 秒，在九张随机地图上使用 18 个种子，每个种子交换一次座位，共 36 局。大局比分按胜场统计，本局折线显示 25 轮累计得分，纵轴为 0–250 分，第 25 轮包含终局结算。在走势图旁选择已完赛的局号即可回看。

```sh
npm run monitor -- --match v3-vs-v1 --first-seed 48001 --games 20
npm run monitor -- --match v2-vs-v1 --first-seed 48001 --games 20
npm run monitor -- --match v3-vs-v2 --first-seed 61001 --games 40 --simulations 1024
npm run monitor -- --match v0.4-vs-v3 --maps random --first-seed 120001 --games 36 --simulations 1024
npm run monitor -- --match v0.4-vs-v1 --maps random --first-seed 120001 --games 36
```

v0.4 至 v0.7 对测默认采用 `--maps random`，其余对测默认采用 `--maps standard`。随机模式每 18 局覆盖九张图，每张图的四个起点不重复抽取直到用完。每对换座局的双方共用地图和起点，方便单独比较走棋。相同首个种子可复现地图顺序和城堡位置。标准模式固定一号图中央。

各版本对测都可加 `--simulations 1024` 让双方每步最多运行 1,024 次模拟，另设 30 秒安全上限。强制动作和最后一轮的确定性求解可以提前结束。固定模拟数适合比较每次推演的效果，等时赛能反映实际思考成本。两种预算应分别统计。旧版 V1 的 1 秒与 96 次模拟对比仍可用 `--match mcts-budgets` 启动。

### 长线规划与搜索深度

[原版 CatBoost 每步 5 秒对 2 秒的 72 盘换座赛](docs/duel-catboost-5s-vs-2s-2026-12-21.md)只改变搜索时间。5 秒方 44 胜 28 负，场均领先 3.06 分。以下分层深搜实验另外改变了搜索策略。

双人高级 CatBoost 可试用[分层深搜](docs/duel-depth-2026-12-20.md)和末轮骰局复核。运行 `npm run dev -- --deep-5s` 后，双人高级 AI 和双人「行动建议」都使用该配置。其他难度、三四人局与默认启动方式保持原样。每个需选择的动作独立计时，一个回合可能包含多步。

运行 `npm run dev -- --adaptive-5s` 可试用动态整回合搜索，同样保留末轮骰局复核。当前小轮仍逐动作搜索。下次掷骰后，每个整回合节点初始束宽为 4，访问到第 32、128、512 次时分别扩到 8、16、32。扩宽时保留已有路线的统计和骰局样本。原生开关 `--duel-adaptive` 已包含分层参数，网页配置对应对测预设 `catboost-adaptive-review`。

运行 `npm run dev -- --pure-5s` 可试用双人纯 MCTS。原生开关是 `--duel-pure`，对测预设为 `catboost-pure`。树内逐动作搜索，优先试遍未访问的合法动作，全树使用固定探索系数 5 的 UCT。每次模拟独立采样骰子和剩余供应，离开树后按单步启发式走到第四轮末，用同一套 CatBoost 估值。提前终局按实际排名和分差回传。纯版关闭整回合束搜索、骰局复用、第二轮估值和末轮求解。

运行 `npm run dev -- --wide-5s` 可试用束宽 8 的分层版。下一轮起，每个整回合节点用宽度 8 的束搜索生成候选，UCT 先看前两条，每累计 64 次访问多开放一条。对测预设为 `catboost-wide8-step64`，保留 `--deep-5s` 的末轮复核。

局部加宽实验只改变下一轮的整回合候选。单层版对下一轮先手立即开放 8 或 16 条，双层版对下一轮双方立即开放 8 条。其余整回合沿用束宽 4，起初开放 2 条。对测预设分别为 `catboost-first8`、`catboost-first16`、`catboost-double8`。

分层深搜保留当前小轮的逐动作决策。下次掷骰后，宽度 4 的束搜索为每位玩家生成整回合候选，从第三轮起放慢随机结果池的扩张。默认在第二、第四轮结束时估值，遇到终局直接结算。下列命令可检查单步统计。

```sh
npm run build
echo '2 135 1 2 0 0' | build/burgundy --duel-search catboost --duel-layered --duel-last-roll \
  --budget-ms 5000 --search-stats | node -p "JSON.parse(require('node:fs').readFileSync(0, 'utf8')).searchStats"
```

当前小轮计为第一轮。`thirdRoundPaths` 和 `fourthRoundPaths` 统计在树内进入第三、四轮选招的路径数。`thirdRoundCompared` 和 `fourthRoundCompared` 还要求在树内走完该轮，双方都在已尝试至少两个分支的节点重选已访问的走法。各计数除以 `simulations` 得到比例。

对测预设 `catboost-turns` 只启用 `--duel-future-turns`，`catboost-focused` 仅调整内部搜索参数，`catboost-combined` 同时启用两项。`catboost-layered` 使用独立开关 `--duel-layered`，已包含跨轮整回合和内部分层参数，可与 `--duel-horizon six` 合用。

`catboost-layered-review` 在分层版上加 `--duel-last-roll`，对应网页 5 秒配置。第 24 轮后手用掉第一颗骰子后，每次决策最多比较四条路线，包括后续购买和奖励。两版都复用第二轮结束时同一路径、同一公开结果的估值。要单独测复核效果，可运行 `node scripts/duel-series.mjs --match catboost-layered-review-vs-catboost-layered --budget-ms 5000 --games 2 --jobs 2 --first-seed 84000001 --dir build/review-5s`。

[双方每步 2 秒、高手选址的 76 局换座赛](docs/duel-planning-2s-2026-12-15.md)中，长线规划对逐动作加深基线 62 胜 14 负，场均高 15.55 分。双方未使用树模型。

[估值函数逐项说明和对测](docs/duel-planning-2026-12-15.md) 包含一盘中局的分差计算、调参前后的 2 秒树深和换座赛结果。对测预设「适度深搜」使用下列四项参数。v0.8、v0.9 和 CatBoost 已包含逐动作加深，使用这些版本时省略 `--duel-deeper`。

```sh
echo '2 135 1 2 0 0' | build/burgundy --duel-search v0.4 --duel-deeper \
  --duel-width-pct 60 --duel-exploration-pct 80 --duel-reveal-min 4 --duel-fresh-every 6 \
  --budget-ms 2000 --search-stats
```

| 参数 | 默认 | 范围 | 调整方向 |
| --- | ---: | ---: | --- |
| `--duel-width-pct` | 100 | 10–200 | 降低后，树内节点随访问次数增加新候选的速度变慢。 |
| `--duel-exploration-pct` | 100 | 10–200 | 降低后，树内 UCT 更倾向当前平均分差高的动作。 |
| `--duel-reveal-min` | 8 | 1–64 | 降低后，同一路径能更早复用过去抽到的骰子和市场。 |
| `--duel-fresh-every` | 4 | 2–16 | 增大后，强制独立抽样的间隔变长。 |

参数均为整数，可以单独改动。根节点沿用原来的扩展和探索系数。用 `--duel-horizon six` 可把含本轮的最远推演改到第 6 轮。检查实际树深时，看 `branchingDecisions / simulations` 和 `thirdRoundPaths / simulations`。

换座赛可用 `-vs-` 连接 `v0.4-deeper`、`v0.4-focused`、`v0.8`、`v0.9`、`v0.9-focused`、`catboost`、`catboost-endgame`、`catboost-five`、`catboost-wins` 中的任意两个预设。带 `-focused` 表示适度深搜。双方按高手预设选址，默认每步各 1 秒。用 `--budget-ms 2000` 指定等时预算，或用 `--simulations` 指定固定次数。

加 `--phase-five-from 旧赛目录` 可直接从已完赛棋谱的第 21 轮换座续下。沿用原地图、城堡和前 20 轮全部行动，每个种子取局号最小的一局，按种子升序选足一半局数。旧赛目录应与输出目录分开，此时省略 `--first-seed`。记分牌保留全程得分走势，旧谱部分的用时和搜索记录留空。

```sh
node scripts/duel-series.mjs --match v0.9-vs-v0.4-deeper --dir build/plan-768 --first-seed 330001 --games 144 --simulations 768 --jobs 8
node scripts/duel-series.mjs --match v0.9-focused-vs-v0.9 --dir build/depth-1024 --first-seed 340001 --games 72 --simulations 1024 --jobs 8
```

### 知识估值版对逐动作加深版

[知识估值对测报告](docs/duel-knowledge-2026-12-15.md) 包含九项场均分、各类知识板块的贡献和每步 2 秒的复查。双方均按高手预设选址。v0.8 已包含逐动作加深和骰局复用，命令行单步选招时使用 `--duel-search v0.8` 即可。对手使用 `--duel-search v0.4 --duel-deeper`。

以下命令复测 108 个开局，每个开局交换座位。省略 `--simulations 1024` 时双方每步各 1 秒。新生成的换座赛棋谱中，`knowledgeScores` 按左右双方记录终局知识分。实时记分牌同时显示已完赛的场均总分和知识分。

```sh
node scripts/duel-series.mjs --match v0.8-vs-v0.4-deeper --dir build/knowledge-1024 --first-seed 280001 --games 216 --simulations 1024 --jobs 8
npm run monitor -- --live-dir build/knowledge-1024 --port 5189
```

要对照此前 2 秒对 1 秒的比赛，可以固定右侧 v0.4 加深版每步 1 秒，只将左侧换为 v0.8 每步 2 秒。

```sh
node scripts/duel-series.mjs --match v0.8-2s-vs-v0.4-deeper-1s --dir build/knowledge-2s --first-seed 210001 --games 10 --jobs 10
```

### 逐动作加深版对原版 v0.4

[逐动作加深实验报告](docs/duel-deep-2026-12-15.md) 同时记录了固定局面的决策深度和两种时间预算下的换座赛结果。

左侧加深版分别给 1 秒、2 秒，右侧原版固定 1 秒。两组用相同的种子、地图、城堡和座位顺序。下列命令中的并发数适用于 10 核机器。可以降低 `--jobs`。用同样的目录和参数可接续中断的比赛。

```sh
node scripts/duel-series.mjs --match v0.4-deep-1s-vs-v0.4 --dir build/duel-deep-20261215/1s --first-seed 190001 --games 18 --jobs 4
node scripts/duel-series.mjs --match v0.4-deep-2s-vs-v0.4 --dir build/duel-deep-20261215/2s --first-seed 190001 --games 18 --jobs 6
```

要测试复用随机结果的版本，选择 `v0.4-deeper-1s-vs-v0.4` 或 `v0.4-deeper-2s-vs-v0.4`，并为每组指定单独的 `--dir`。右侧仍为原版 v0.4 每步 1 秒。

可分别启动[加深 1 秒记分牌](http://127.0.0.1:5183/)和[加深 2 秒记分牌](http://127.0.0.1:5184/)。

```sh
npm run monitor -- --live-dir build/duel-deep-20261215/1s --port 5183
npm run monitor -- --live-dir build/duel-deep-20261215/2s --port 5184
```

### 高手选址对随机选址

双方都用 v0.4 的 `--duel-deeper` 逐动作搜索，每步各 1 秒。左侧使用游戏内的高手选址预设，按地图和开局先后手确定城堡格。右侧从该图的四个城堡格中按乱序轮换抽取，一号图也参与抽取。两边抽到同一格时仍保留该局。换座后保持地图、种子和随机方的格号，高手方按新的行动顺位选址。抽签独立于游戏内的骰子和供给。

每局存档中的 `castles` 按座位记录两个实际起点，格号从 0 开始。记分牌按选址策略显示双方的格号，从 1 开始。复测命令及分项结果见[城堡选址对照报告](docs/duel-castles-2026-12-15.md)。

```sh
node scripts/duel-series.mjs --match v0.4-deeper-castles --dir build/duel-castles-20261215/1s-76 --first-seed 210001 --games 76 --jobs 10
npm run monitor -- --live-dir build/duel-castles-20261215/1s-76 --port 5187
```

### 高手选址下逐动作加深版 2 秒对 1 秒

双方同用 v0.4 的 `--duel-deeper`，按游戏内高手预设选址。左侧每步 2 秒，右侧 1 秒。每个种子交换一次座位，棋盘和按先后手分配的起点保持不变。只使用限时预算。详见[两种预算的换座赛报告](docs/duel-deeper-budgets-2026-12-15.md)。

```sh
node scripts/duel-series.mjs --match v0.4-deeper-expert-budgets --dir build/duel-deeper-budgets-20261215/2s-1s --first-seed 210001 --games 76 --jobs 10
npm run monitor -- --live-dir build/duel-deeper-budgets-20261215/2s-1s --port 5188
```

### v0.4 整回合对逐动作，每步各 1 秒

左侧为整回合，右侧为逐动作。双方都用 `--duel-horizon tree4`，仅左侧加 `--duel-turns`。每次决策只执行首步，下一步重新搜索。共 18 个随机开局，每张地图选两个不同的初始城堡，每个开局换座打两局。

分别启动并行比赛与[本地实时记分牌](http://127.0.0.1:5182/)。第一条命令可以接续原赛程，独立比赛请另选目录。每局文件在本地保留逐步搜索计数，记分牌只读取比赛进度与得分。

```sh
node scripts/duel-series.mjs --match v0.4-turns-vs-v0.4 --dir build/duel-turns-vs-v0.4-20261215 --games 36 --first-seed 180001 --jobs 9
npm run monitor -- --live-dir build/duel-turns-vs-v0.4-20261215 --port 5182
```

### v0.7 对 v0.4，固定模拟次数

并行换座赛可以指定每步模拟次数。省略 `--simulations` 时两个版本各用 1 秒。不同预算使用各自的存档目录。

```sh
node scripts/duel-series.mjs --match v0.7-vs-v0.4 --dir build/duel-v0.7-vs-v0.4 --games 72 --first-seed 170001 --simulations 2048
```

### v0.6 对 v0.4，每步各 1 秒

首轮实验在 35 组完整换座后停止，v0.6 为 34 胜 36 负。详见[对测与建筑奖励复盘](docs/duel-search-2026-12-15.md)。下方命令会接续原赛程，独立实验请另选目录。

九张图各 18 个开局，每个开局换座打两局。在两个终端分别运行比赛与[记分牌](http://127.0.0.1:5180/)。中断后使用相同的比赛命令可以续跑。

```sh
node scripts/duel-series.mjs --match v0.6-vs-v0.4 --dir build/duel-v0.6-vs-v0.4-20261215 --games 324 --first-seed 160001
npm run monitor -- --live-dir build/duel-v0.6-vs-v0.4-20261215 --port 5180
```

### v0.5 对 v0.4，每步各 1 秒

可以用 `npm run monitor -- --match v0.5-vs-v0.4 --first-seed 150001 --games 50` 串行运行。以下两条命令分别启动并行换座赛和[实时记分牌](http://127.0.0.1:5179/)。左侧始终是 v0.5，同一组内交换座位，共用地图、起点和种子。按时间截止时，机器负载会影响每步完成的模拟次数。

```sh
node scripts/duel-series.mjs --match v0.5-vs-v0.4 --dir build/duel-v0.5-vs-v0.4-20261214 --games 50 --first-seed 150001
npm run monitor -- --live-dir build/duel-v0.5-vs-v0.4-20261214 --port 5179
```

### v0.4 每步 2 秒对 1 秒

分别运行以下两条命令。首条命令并行跑双人对局，第二条命令提供[实时比分和大局胜场](http://127.0.0.1:5178/)。25 个开局各换座一次，同一开局双方共享随机地图、起始城堡和种子。左侧始终是 2 秒方。原生搜索选项 `--budget-ms` 控制每步软时限，强制行动和确定性终局求解可以提前返回。

```sh
node scripts/duel-series.mjs --dir build/duel-v0.4-2s-vs-1s-20261214 --games 50 --first-seed 140001
npm run monitor -- --live-dir build/duel-v0.4-2s-vs-1s-20261214 --port 5178
```

对局文件逐步保存棋谱、用时、每轮得分和局号。若计算中断，用原参数重新运行第一条命令即可恢复。默认并发数取可用 CPU 数，可用 `--jobs` 降低并发数。新开一组比赛时更换目录，避免覆盖已保存的棋谱。

并行模型对测可给 `scripts/two-ply-arena.py` 添加 `--live-dir build/puct-retest/live`，使用空目录并重新编译支持直播事件的实验引擎。运行 `npm run monitor -- --live-dir build/puct-retest/live --port 5176` 可查看全部进行中和已完赛的对局。若对测在远端运行，把远端直播目录中的 JSON 文件持续同步到本地同一目录即可。

使用 `npm run monitor -- --games 20 --resume build/monitor-20.json` 可以保存每一步进度，中断后用相同命令继续。

要比较快速价值模型与原版每步 1 秒的 MCTS，可以用以下命令单独开赛。同一开局交换座位，双方过 200 分的判定按终局结算后的实际分数。

```sh
npm run monitor -- --match value-vs-mcts --first-seed 6000100 --games 20 --resume build/monitor-value-vs-mcts.json --port 5175
```

### 双人棋盘策略网络实验

实验引擎输出当前玩家可见的两座庄园、货仓、资源和合法动作。训练标签是原版 100ms ISMCTS 的根节点访问次数和整局终局分差。GNN 与 MLP 共用输入、策略头和价值头。GNN 聚合相邻格以及同区域格子，MLP 用可学习的全盘线性变换混合位置。以下命令在 Linux 和带 C++17 标准库的编译环境运行，需要 PyTorch 和 NumPy。

```sh
mkdir -p build/graph-pilot
c++ -std=c++17 -O3 -Icpp scripts/graph-game.cpp cpp/data.cpp cpp/game.cpp cpp/search.cpp cpp/value_model.cpp cpp/value_features.cpp -o build/graph-pilot/game
python3 scripts/graph-data.py build/graph-pilot/game build/graph-pilot/data --games 152
python3 scripts/graph-policy.py train --engine build/graph-pilot/game --data build/graph-pilot/data --out build/graph-pilot/results --device cuda --epochs 8
python3 scripts/graph-policy.py arena --engine build/graph-pilot/game --out build/graph-pilot/results --games 48
python3 scripts/graph-policy.py duel --engine build/graph-pilot/game --out build/graph-pilot/results --games 100 --seed 15301000
```

训练按整局留出最后 24 个种子，按验证集策略交叉熵为每种结构各保留一份权重。比赛使用独立种子和标准庄园，双方交换座位。推理为 CPU 上的 PyTorch 贪心选招。逐局结果保存在输出目录。

六角片特征版用 70 个可组合的属性编码 49 种牌面，包括触发时机、作用对象、数量和目标类型。规则引擎还为每个候选生成 14 个数值，包括即时得分及其来源、工人和银币净变化、终局知识分增量、拿取后的几何落点和市政厅的免费放置机会。拿取后的落点忽略未来骰点，市政厅只向后看一次免费放置。训练时从旧棋谱的公开信息重建每一步，并校验完整合法动作列表。实战由同一段规则代码生成特征。

用上面的编译命令生成新版实验引擎后，复用同一批棋谱做对照。权重包含特征版本，旧权重自动使用原编码。棋谱重建需要 Python 3.10 或更高版本。

```sh
python3 scripts/graph-policy.py train --features effects --models gnn --engine build/graph-pilot/game --data build/graph-pilot/data --out build/tile-effects-pilot/results --device cuda --epochs 8
python3 scripts/graph-policy.py duel --engine build/graph-pilot/game --out build/tile-effects-pilot/results --opponent build/graph-pilot/results/gnn.pt --games 100 --seed 15301000
python3 scripts/graph-policy.py arena --models gnn --engine build/graph-pilot/game --out build/tile-effects-pilot/results --games 48 --seed 15201000
```

#### 黄色知识与建筑的局面特征

使用 `--features plans` 训练双人策略网络。它沿用 `effects` 的牌面和 14 个候选动作特征，为拿取、购买或放置知识及建筑再提供 33 个数值和 49 个奖励牌面标志。新旧权重可直接换边对战。

| 知识编号 | 局面中计算的量 |
| --- | --- |
| 1 | 开关同城重名建筑许可，比较预备区、公共货仓的建筑各多出哪些合法落点，分别计数。 |
| 2 | 已建矿山数乘以剩余阶段结算次数；另数预备区和公开货仓中已有落点的矿山。 |
| 3、4 | 按手中有几种货统计可卖几叠，分别计算卖完这些货时额外获得的银币或工人。 |
| 5、6 | 5 比较启用双仓前后，按货种容量最多能多装几件货；另数可见的船。6 看编号仓有哪些不同牌面、银币和本回合购买资格。 |
| 7 | 对可见牲畜枚举合法牧场，计算同种重计分时能多得几分，分别取储备和市场的最高值。 |
| 8–12 | 固定当前可放置的预备牌、非空编号仓和可出售的货，遍历六种骰点比较启用前后的费用，并统计手中未用骰子新能负担的目标。 |
| 13、14 | 计算单次招募的额外收入。对本回合可执行的招募，比较 13 的额外银币能否开启购买，以及 14 的额外工人能让剩余骰子多做哪些行动。 |
| 15、25 | 分别按已售货种、已售件数计算当前终局分，并分开统计手里及公开货仓里可继续贡献的货物。 |
| 16–23 | 按引擎指定的建筑种类计算已兑现的终局分，并统计储备、公共货仓中已有合法落点的匹配建筑。 |
| 24、26 | 24 统计尚未建造、已有落点的新物种；26 统计还能领取颜色奖励且只差一格或两格的颜色数。两者都通过终局规则计算已兑现分数。 |

仓库枚举真实可卖货叠，统计最高即得分、知识分和资源收益。木工作坊、教堂、集市按各自的合法免费拿取集合编码具体奖励牌面，并计算其中有落点的牌面数和最高放置得分。市政厅枚举免费放置，记录哪些板块能放、能得多少分以及有多少选择可继续触发行动。招待所和银行分别计算额外工人新解锁的行动和银币是否达到可购买条件。瞭望塔的固定四分由引擎计入即时得分。

实际放置按选定格子计算。拿取或购买时，枚举这张牌当前的几何合法落点，各字段分别取最大值，奖励牌面取并集。此时的估算忽略未来放置的骰点成本，不同字段的最大值可能来自不同格子。储备和货仓的机会均以当前公开局面为准。

#### 对象编码与后续局面预测实验

`--features entities` 在 plans 版上增加对象编码和可变长度的建筑奖励分支。对象 Transformer 默认使用 3 层、隐藏维度 256、4 个注意力头和 512 维前馈层。各层共同处理双方庄园的 74 个格子、预备区和货仓里逐块可见的板块。候选动作引用实际的来源板块和位置。免费拿取或放置的每个分支分别保留奖励牌面、来源、替换的板块与落点。对于从市场拿取建筑或奖励板块后的放置，分支标明它是忽略未来骰点的假设。

模型对每个分支预测七项公开量的变化：分数、工人、银币、货物件数、预备区数量、按当前庄园计算的终局知识分，以及现有矿山在余下阶段可兑现的知识 2 工人收入。离线训练从当前局面的全部合法动作生成标签；不推进到下次掷骰或补货。实战只传入对象和合法分支，由网络预测变化并为各分支打分、加权汇总。同一公共状态下的走法共享对象编码。牌面采用已有的规则标签和可学习的 ID。对应的研究思路见 [Cardsformer 原文](https://doi.org/10.3233/FAIA230581)。

使用前述命令重新编译实验引擎，用同一数据目录运行以下对照。复现早期 1 层、48 维的实验时，为训练命令添加 `--entity-layers 1 --entity-width 48`。每个输出目录仅保留验证集策略交叉熵最低的一份权重。

```sh
python3 scripts/graph-policy.py train --features entities --models gnn --engine build/graph-pilot/game --data build/graph-pilot/data --out build/entity-3x256/results --device cuda --epochs 8
python3 scripts/graph-policy.py train --features entities --transition-weight 0 --models gnn --engine build/graph-pilot/game --data build/graph-pilot/data --out build/entity-3x256/noaux --device cuda --epochs 8
```

全天训练入口为 `scripts/long-entity-train.py train`。传入 `--run-dir`、新版实验引擎的 `--engine` 和保存完整教师棋谱的 `--seed-data`。训练默认从零开始，持续 24 小时。最后 24 个旧棋谱种子用于固定验证集，CPU 同时采集新的 100ms ISMCTS 双人对局。训练使用最多 160 局的滚动样本池，混入历史对局。

每两小时保留一个权重，在相同的 50 个开局换边评测 100 局，另有初始化对照。SwanLab 记录训练和验证指标、胜率、分差及每轮比分。进程中断后，可使用同一目录、GPU 和配置重新启动，读取定期覆盖的 `train/resume.pt`。训练截止时间记录在 `status.json`，最后一场评测可在训练结束后完成。

#### 行动力模型的内存自对弈

用上面的命令重编实验引擎。首次运行使用空输出目录。下面的短实验从随机权重开始，双方均由原版 ISMCTS 执棋。训练和验证都现场生成，无需旧棋谱。另加 `--swan-mode online` 可将指标同步到已登录的 SwanLab。

```sh
CUDA_VISIBLE_DEVICES=4 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 python3 scripts/selfplay-mobility.py --engine build/graph-pilot/game --out build/selfplay-mobility --games 3000 --sims 800 --workers 12 --validation-games 24 --arena-games 100 --device cuda:0
```

训练、验证、评测种子分别从 22000000、21000000、23000000 开始。训练与验证每次搜索固定 800 次模拟，按种子顺序消费。每新收 8 局，从内存中最近 160 局抽最多 4096 个决策训练。对局通过管道传输，不写棋谱。用相同引擎和配置重启时，从 `resume.pt` 恢复并按种子重新生成回放窗口。用新目录从头复跑。不同编译环境与 GPU 可能产生数值差异。

短实验滚动保存恢复点和验证集策略交叉熵最低的 `gnn.pt`。训练结束后，最佳权重引导的 PUCT 与原版 ISMCTS 各用 100ms，在 50 个开局换边比赛，评测结果汇总到 `arena.json`。

全天训练将 `--games 3000` 换成 `--hours 24`。每两小时用当时的模型并行评测 100 局，覆盖同一份 `arena-current.pt`，仅保留各次评测汇总。已有短实验可在原目录加 `--hours 24 --extend`，等待原进程释放训练锁，恢复权重和优化器，截止时间从原始启动时刻计算。

#### 两层模型搜索

用上面的编译命令重建实验引擎，传入一份 `entities` 权重即可做换边对测。下面的命令让模型向前走两个合法动作，与每步 100ms 的原版 ISMCTS 比赛。输出 JSON 保存逐局胜负、25 轮比分和每个非强制决策的耗时。

```sh
python3 scripts/two-ply-arena.py --engine build/graph-pilot/game --weights build/entity-3x256/results/gnn.pt --mode beam --opponent mcts --games 40 --seed 18713000 --out build/two-ply/results
```

`beam` 在根节点取策略的前三个不同动作，再补上手工估值首选。每个后继由实际行动方的策略保留两个回复。跨轮掷骰和补货按公开信息最多抽两个样本，对同一回复的样本先求均值。若仍由自己行动，取对自己最好的回复；换人时取对手最好的回复。非终局叶子的分差估计取模型价值和手工估值的均值，终局按实际结算。可用 `--width`、`--replies`、`--worlds` 调整宽度和采样数。

`greedy` 直接选策略首选。`root` 用策略首选调整根节点展开顺序，再运行 ISMCTS。`hybrid` 用两层搜索的排序调整根节点展开顺序，再运行 ISMCTS。后两种模式从引擎发出局面时开始计时，推理与搜索共用软预算。用 `--opponent greedy` 可直接对比同一权重的贪心策略。

用 `--mode hybrid --opponent mcts --ms 1000` 可让双方每步各用 1 秒。再加 `--opponent-ms 100` 可将原版对手固定为 100 毫秒，单独比较实验方增加搜索时间的收益。对比不同实验方预算时，使用相同的 `--seed` 并分别指定 `--out` 目录。

`--mode model-trials --width 8 --trials 4` 让冻结的策略在根节点提名最多八个不同的合法动作。ISMCTS 对每个候选轮流模拟四次，同一轮试搜共享初始骰子和补货样本。试搜的访问与分差计入搜索树，之后回到普通 UCT 和渐进扩展，其余合法动作仍能获得访问。最终采用访问最多的动作。`--mode heuristic-trials` 使用手工排名提名相同数量的候选。两组共用计时和回传逻辑，模型推理也计入每步预算。每局的 `trial_stats` 记录候选数、试搜次数、总模拟数和最终走法是否来自提名。

`--mode model-puct` 在每次根节点选择时使用模型对全部去重合法动作的 softmax 概率，温度为 1。`--mode uniform-puct` 在相同的根节点动作上分配均匀概率。两个版本都运行一次相同的模型推理并计入预算。根节点按 `Q + c × P × sqrt(max(1, N)) / (1 + n)` 分配访问，其中 Q 使用胜利点分差，未访问动作使用根节点的平均分差，默认 `--cpuct 5`。内部节点沿用原版 UCT，终选取根访问最多的动作。使用 `--mode model-puct --opponent uniform-puct --ms 1000` 可直接比较先验；另用 `--opponent mcts` 分别与原版对测。逐局 `puct_stats` 记录实际访问量、访问过的动作数和模型首选获得的访问次数。
