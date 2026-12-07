# 勃艮第城堡

中文本地桌游，支持 2 至 4 人。可以独自对战 AI、多人在同一台设备轮流操作，或混合真人与 AI。首次打开即开始双人标准局，在右上角「新对局」可以更改人数、难度、庄园和起始城堡。

## 启动

需要 Node.js 18 或更新版本，以及支持 C++17 的 GCC 或 Clang。macOS 可使用 Xcode Command Line Tools。项目没有 npm 第三方依赖。

```sh
npm run dev
```

打开 [本机棋桌](http://127.0.0.1:5173/)。第一次启动会编译 C++，后续只在源码变更后重编。自选端口可用 `npm run dev -- --port 5174`。浏览器经本地 Node 服务调用原生引擎，游戏运行期间需要保持服务开启。所有美术随项目提供。

```sh
npm run build
npm test
```

## 如何开始

骰子、行动选择与确认都在顶部导航下方的固定行动栏中。棋盘和货仓在行动栏下方滚动。

1. 选骰子，再点货仓里的六角地块。同点货仓有酒红边，调点拿取所需的工人数标在仓名旁。如果三个预备槽都已占用，先选要替换的旧地块。核对后点「确认拿取」，地块进入预备区。
2. 点预备地块和地图上的目标格，再点「确认建造」。绿色勾号表示可直接建造，数字标记表示所需工人数。建成船只后，可点货仓的方形货物牌装货，有多种装法时在棋桌上选一种。
3. 卖货时，直接点自己持有的货物，或用行动栏的「出售货物」。核对整叠数量、收益和调点花费后点「确认出售」。每回合还可花 2 银币购买一块地块，点「确认购买」后才付费。确认前可点「取消」或按 Esc 回到选择。
4. 「行动建议」会针对当前局面搜索一步，点击后才执行。点击对手玩家条上的「查看领地」可查看其庄园、储备和货物。「查看投货与顺位」可查看白骰、货物、顺位、颜色奖励。
5. 行动后自动保存在当前浏览器。刷新会恢复相同的骰子、公共供给和待结算效果。「行动记录 → 逐步回看」能检查每一步之后的领地与资源。

## 规则范围

采用 2011 年经典基础版。标准开局使用 1 号庄园中央城堡。自选开局提供基础盒内全部九种庄园，每位玩家可以独立选图，并在预览图上点选起始城堡。

五阶段各五轮，每位玩家共用 50 次基础骰行动。引擎处理 164 枚地块的分池、不同人数的货仓与黑市补给、工人循环调点、三格预备区、三类货物上限、船只顺位、牧场重复计分、8 种建筑、26 种知识、连锁行动、区域完成与颜色竞速奖励。终局结算余货、银币、工人与知识，同分先比较空格数，空格较多者优先，再比较行动轨后位。基础游戏之外的葡萄园、贸易路线、盾牌和 Châteauma 等扩展另属其他玩法。

规则核对依据为[经典版原版规则书](https://www.brettspiele-report.de/images/d/die_burgen_von_burgund/Spielanleitung_Die_Burgen_von_Burgund.pdf)。九张版图逐格核对了地形与骰点。[Yucata 庄园图册](https://www.yucata.de/en/Rules/CastlesOfBurgundy2#ch_13)

## 板块美术

六种方形货物牌取自典藏版规则书第 2 页的组件图，保留原画和骰点，保存在 `web/assets/goods/`。公共货仓、玩家库存和阶段供给使用同一套牌面。

棋桌使用 49 种板块面，包括 8 种建筑、26 种知识、12 种牲畜数量组合和城堡、船只、矿山。图像取自 Awaken Realms 与 Ravensburger 发布的《The Castles of Burgundy: Special Edition》规则书。城堡采用典藏版的酒红色，第四类牲畜显示为山羊。3 只绵羊直接取自整块示例，其余牲畜使用同一规则书中的动物与草地，按相应数量重新排布。知识 6、15、26 保留典藏插画，在界面上按经典版能力标记。棋桌横幅使用另一幅原创城堡山谷插画。[典藏版规则书，第 2、7–9、11–13 页](https://awakenrealms.com/images/download/CoB/CoB_Rulebook_285x210mm%20%5B28%20pages%5D.pdf)

<details>
<summary>横幅插画的生成信息</summary>

使用内置 ImageGen，项目文件为 `web/assets/valley.webp`。生成提示如下。

> Use case: illustration-story. Wide landscape plate for an artisanal medieval French board-game table. A fine detailed hand-colored antique etching of a French Burgundian château with round turrets and red conical roofs rising on a riverbank hillside in the right third, a small stone bridge and a patchwork of luminous vineyards in foreground left. High oblique panoramic perspective, winding serpentine blue-green river, miniature cypress and broadleaf trees, pale blue ridgelines receding in the distance, ochre warm sky. A finely crafted offset-printed vintage travel illustration, crisp engraved contour line hatching, delicate grain on cream paper, faded sage and bronze, straw gold and brick-red accents, pale parchment highlights. Full bleed panorama, exceptionally wide horizontal composition suitable for cropping to 2.8:1 in an in-game board header, dominant castle visible in middle band. No text, letters, frame, logo, UI or border.

</details>

## 引擎与搜索

- `cpp/data.cpp` 定义版图、地块分池、货仓组合及板块说明。
- `cpp/game.cpp` 枚举合法动作并推进状态。网页上的选择、AI 搜索和逐步回看均经这套规则校验。
- 休闲档会在局面估分上加入扰动，标准档比较本回合的候选走法。困难档使用信息集蒙特卡洛树搜索（ISMCTS），每次选招的搜索预算为 1 秒，只有一个可选动作时立即返回。每次模拟最多推演到自己下个回合结束。休闲、标准和困难档的「行动建议」均调用困难档，两个模型档的提示调用本档。点击建议会执行页面显示的那一步。
- 搜索保留桌面上已经公开的骰子、货仓和本阶段的五件货物，重新抽样未揭晓的骰子和袋中顺序。同一条行动路线在出现相同公开结果时共享搜索统计，揭晓不同骰面或新市场时分支。搜索先尝试启发式评分较高的动作，随后逐步扩大候选范围。
- `cpp/bridge.cpp` 按种子、版图设置和行动序列重建局面，输出公开状态。模型权重随本地 C++ 引擎编译，游戏可离线运行。
- `tests/native.cpp` 核对边界规则、搜索的信息隔离和 21 场完整比赛。`tests/bridge.mjs` 验证提示不改变棋局、行动序列可还原、自选开局和全部板块图片。

参考 Jaipur 的规则与搜索分层、种子复现、合法动作索引和本地存档设计。本项目通过本地原生进程运行 C++。

## 双人价值模型

在「新对局」选择两人后，可以使用两种模型对手。

- **价值模型**与标准档一样，取最多五个不同的候选走法，在同一个抽样局面中推演到自己这回合结束。回合末采用模型校正值的一半来比较终局分差。这样可以一起考虑两颗骰子和建筑引发的连锁动作。
- **价值模型＋搜索**沿用困难档的 1 秒信息集搜索，在推演停止时用模型估算终局分差。真正到达终局时按规则结算，包括同分破平。

引擎先为每位玩家估算局面价值，把可用骰子、工人、库存和待结算的连锁动作折算成分数。一个含 32 个隐藏单元的小网络根据公开的阶段进度、庄园扩展、区域完成情况、知识和预备地块，学习如何修正这个估分。双方共用一组权重，两席估分相减就是预测终局分差。

训练使用完整双人对局的最终得分和分差，还从同一局面生成多个候选动作，让模型学习标准档或搜索教师更倾向的走法。生成训练局、选择最佳权重和最终评估各用一组独立种子。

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
| 价值模型 对 标准 | 921001–921064 | 74 胜 54 负 | 179.97 / 175.56 | 10 / 6 |
| 快速价值模型 对 原版困难，每步 1 秒 MCTS | 6000100–6000109 | 7 胜 13 负 | 166.80 / 180.00 | 0 / 3 |
| 价值模型＋搜索 对 困难，双方每步 96 次模拟 | 917001–917016 | 17 胜 15 负 | 169.25 / 165.84 | 1 / 0 |
| 价值模型＋搜索 对 困难，双方每步 1 秒 | 923001–923002 | 1 胜 3 负 | 159.75 / 168.75 | 0 / 0 |

## 双人 AI 对测

运行 `npm run monitor`，打开[实时记分牌](http://127.0.0.1:5174/)。默认比较 1 秒搜索和每步 96 次模拟，两种 AI 在 10 个种子上各交换一次座位，共 20 局。大局比分按胜场统计，本局折线显示 25 轮累计得分，纵轴为 0–250 分，第 25 轮包含终局结算。在走势图旁选择已完赛的局号即可回看。

使用 `npm run monitor -- --games 20 --resume build/monitor-20.json` 可以保存每一步进度，中断后用相同命令继续。

要比较快速价值模型与原版每步 1 秒的 MCTS，可以用以下命令单独开赛。同一开局交换座位，双方过 200 分的判定按终局结算后的实际分数。

```sh
npm run monitor -- --match value-vs-mcts --first-seed 6000100 --games 20 --resume build/monitor-value-vs-mcts.json --port 5175
```

### 双人棋盘策略网络实验

实验引擎输出当前玩家可见的两座庄园、货仓、资源和合法动作。训练标签是原版 100ms ISMCTS 的根节点访问次数和整局终局分差。GNN 与 MLP 共用输入、策略头和价值头。GNN 聚合相邻格以及同区域格子，MLP 用可学习的全盘线性变换混合位置。以下命令在 Linux 和带 C++17 标准库的编译环境运行，需要 PyTorch 和 NumPy。

```sh
mkdir -p build/graph-pilot
c++ -std=c++17 -O2 -Icpp scripts/graph-game.cpp cpp/data.cpp cpp/game.cpp cpp/search.cpp cpp/value_model.cpp cpp/value_features.cpp -o build/graph-pilot/game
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
