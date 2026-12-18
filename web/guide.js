const rules = {
  play: `
    <section>
      <h3>从一座城堡开始</h3>
      <p>经营自己的 37 格庄园。每轮用两颗骰子领取地块、扩建庄园、卖货或招募工人。第五阶段结束时，总分最高的领主获胜。</p>
      <h4>第一次行动</h4>
      <p>双人宽屏下，在领地标题旁选骰，在底部选择并确认行动。三至四人局的行动栏在当前领地旁。窗口较窄时行动栏在顶部，手机上在底部。在货仓地块上悬停或长按可查看效果和余骰能建造的位置。手机、平板还可以点公共货仓上方的「查看地块效果」，再点货仓、黑市、预备区或领地上已建的地块查看效果。查看时对手演示会暂停，点「退出查看」恢复操作。</p>
      <p>绿色勾号表示免工，金色数字表示需要的工人，虚线圈仅表示同点。拿取或购买前的标记是预测，确认取得后再建造。建造预览列出即时得分和额外行动，不计尚未执行的奖励、阶段末收入或终局结算。</p>
      <p>「撤销一步」只退回本轮末尾的一步真人行动；「撤回本轮」会同时回退所有玩家。「操作设置」可调节 AI 行动间隔、启用双击确认和查看快捷键。</p>
      <p>例如，你掷出 2 和 5，而 2 号仓有一艘船。先点 2 点骰和二号仓的船，点「确认拿取」把船收入预备区。接着选 5 点骰，点预备区的船，再点起始城堡旁高亮的蓝色 5 点格。核对位置后点「确认建造」。再点货仓里的方形货物牌或行动栏中的装船方案，核对装船后库存，点「确认装船」。</p>
      <p>状态栏显示全局轮次和本阶段进度。对手行动前，行动栏会预告整条路线。棋盘上的编号与行动栏一一对应。酒红色实线框表示当前选择，箭头指向接下来要看的位置，绿色框表示落点。点「暂停」可逐步查看。</p>
      <p>「货物点数」从左到右显示本阶段五轮的货物牌，酒红色标出本轮。每轮开始时掷白骰，决定把这张货物牌放入几号仓。点轮次或白骰可以查看每轮货物、船轨和行动顺序。</p>
      <p>手机上的船轨按下轮顺位从左到右排列，船的颜色对应玩家，数字表示所在格。</p>
      <p>双人宽屏局的对手行动清单在顶部状态栏，其他布局在领地旁。清单保留到对手下次行动。点某一步可在当时的棋桌上查看骰子、来源和落点，点「返回对局」继续。点「详情」查看完整记录。点「已售货物」查看卖过的货号、数量及每次卖货的收益。点「分数明细」查看每笔得分和按现有库存、知识试算的终局加分。</p>
      <h4>每颗骰子可以做什么？</h4>
      <ul>
        <li><strong>领取地块</strong>　从与点数相同的编号货仓取一块六角地块，放入自己的预备区。预备区共有三格，满时须先选一块旧地块丢弃。</li>
        <li><strong>建造</strong>　将预备区的一块地块放进庄园。格子的点数须与骰子相同，颜色须与地块相同，并与至少一块已放置的地块共边。随后立即结算地块效果。</li>
        <li><strong>出售货物</strong>　选择与骰子点数相同的货物，卖掉该种全部货物。每次出售获得 1 银币，每枚售出的货物获得等同于玩家人数的分数。</li>
        <li><strong>招募工人</strong>　使用任意一颗骰子获得 2 名工人。</li>
      </ul>
      <p>两颗骰子的行动可按任意顺序执行，也可以重复同一行动。每花 1 名工人，可将一颗骰子增加或减少 1 点，1 与 6 相通。选择行动时，所需工人数会一并列出。</p>
      <h4>每回合一次的黑市购买</h4>
      <p>花 2 银币从黑市选一块地块放入预备区，保留两颗骰子的行动。你可以在第一颗骰子之前、两颗骰子之间，或第二颗骰子及其效果结算完毕后购买。</p>
      <p>建好知识 6 后，同一回合还可以花 2 名工人从编号货仓买一块米色建筑。若所选骰子也能拿到这块建筑，点击地块后可选用骰子或工人。</p>
      <details><summary>开局、补给与行动顺位</summary>
        <p>新对局默认使用 1 号庄园。可以共用一张扩展版图，也可选「自选」为每位领主分别指定庄园。共有基础版 1–9 号、Spielbox 10a–10h 号及德国锦标赛 14 号可选。任意版图都可勾选「板块扩展包」，一起加入新六角片和白城堡。</p>
        <p>随机决定首位玩家，按顺位依次获得 1、2、3、4 名工人。顺位公布后，每位玩家依次从自己版图的红色城堡格中选择起点。双人局中，AI 在基础图上按先后手选用高手常用起点，在扩展图上按地形推荐。</p>
        <p>选完城堡后进入第一轮。每人有 3 枚随机货物和 1 银币。起始城堡不触发效果或得分。</p>
        <p>游戏共 A 至 E 五个阶段，每阶段五轮。阶段开始时更换所有货仓和黑市的六角地块，留下货仓中积存的货物，并公开本阶段的五枚货物。三人局的 6 号仓额外格在 A、C、E 阶段放城堡，在 B、D 阶段放矿山。</p>
        <p>每轮开始时全员同时掷两骰，另掷一颗公共白骰，将本轮货物送到白骰指定的仓。依照本轮行动顺位，每人连续使用两骰。建船可以改善下一轮的顺位，同格时后来抵达者在前。第五轮结束后先结算矿山收入，再开始下一阶段或终局。</p>
      </details>
    </section>`,
  tiles: `
    <section>
      <h3>六种庄园地块</h3>
      <ul>
        <li><strong>城堡 · 酒红</strong>　立即获得一次额外行动。把它当成点数任选的骰子，可领取、建造、售货或招工。新建地块的所有效果继续结算。</li>
        <li><strong>船只 · 蓝</strong>　前进一格顺位，并任选一个编号货仓装载货物。每人最多存三种货物，同种可以任意叠放。所选仓内能装的必须全取，有多个新种类争夺最后一个空位时，由你选择，余货留在原仓。</li>
        <li><strong>牲畜 · 浅绿</strong>　放置时，把同一片牧场的所有同种牲畜一起计分，每只 1 分。例如放入一块 3 羊，牧场中已有 4 羊，本次得 7 分。两块羊之间允许有空格或别的牲畜。</li>
        <li><strong>矿山 · 灰</strong>　每座矿山在每阶段末产出 1 银币，第五阶段也有收入。</li>
        <li><strong>建筑 · 米色</strong>　同一片连续米色区域组成一座城镇，每种建筑限一座。放置时获得一次建筑效果。</li>
        <li><strong>知识 · 黄</strong>　放入庄园后生效。1 至 14 号改变游戏中的行动或收益，15 至 26 号提供终局得分。</li>
      </ul>
      <details><summary>板块扩展包 · 新六角片与白城堡</summary>
        <p><strong>起重机</strong>　选择一种建筑效果立即使用。启用白城堡时也能选它。终局若有建筑计分知识，起重机可另选一种对应建筑计 4 分，最多算一次。</p>
        <p><strong>鹅</strong>　两只鹅计 2 分，自动重计同一牧场里得分最高的一种牲畜。之后在这片牧场放入任何牲畜，鹅都再次计分。结算知识 24 时，鹅独算一种。</p>
        <p><strong>知识 27</strong>　与其他领主在顺位轨上同格时优先。已确定的本轮行动顺序不变。</p>
        <p><strong>知识 28</strong>　自己回合内可以反复用 1 银币换 2 名工人，不用骰子，不占购买次数，也不触发招募奖励。</p>
        <p><strong>白城堡</strong>　共 8 座。建在米色城镇，立即按本轮公共白骰的点数额外行动一次。可以用工人调点，白骰原点数不变。</p>
        <p><strong>知识 29</strong>　终局每座白城堡得 4 分。</p>
      </details>
      <details><summary>基础版八种建筑</summary>
        <ul>
          <li><strong>仓库</strong>　免费选择一种货物，按正常出售规则卖掉整叠。</li>
          <li><strong>木工作坊</strong>　从任意编号货仓领取一块建筑。</li>
          <li><strong>教堂</strong>　从任意编号货仓领取一块城堡、矿山或知识。</li>
          <li><strong>集市</strong>　从任意编号货仓领取一块船只或牲畜。</li>
          <li><strong>招待所</strong>　获得 4 名工人。</li>
          <li><strong>银行</strong>　获得 2 银币。</li>
          <li><strong>市政厅</strong>　从预备区额外建造一块地块，点数任选。应用通常的邻接、颜色及城镇限制，并结算新地块的效果。</li>
          <li><strong>瞭望塔</strong>　立即获得 4 分。</li>
        </ul>
      </details>
      <details><summary>知识 1–7 · 城镇、收入与交易</summary>
        <ul>
          <li><strong>1</strong>　同一座城镇允许重复建造同名建筑。</li>
          <li><strong>2</strong>　阶段末，每座矿山额外产出 1 名工人。</li>
          <li><strong>3</strong>　每次售货获得的银币增加至 2 枚。</li>
          <li><strong>4</strong>　每次售货额外获得 1 名工人。3、4 号同样适用于仓库触发的售货。</li>
          <li><strong>5</strong>　船只可从相邻两个编号货仓同时装货，1 号与 6 号相邻。</li>
          <li><strong>6</strong>　每回合一次，花 2 名工人从 1 至 6 号货仓购买一块米色建筑，放入预备区。不用骰子，不占黑市购买次数。</li>
          <li><strong>7</strong>　牧场得分时，每块参与计分的牲畜地块额外获得 1 分。</li>
        </ul>
      </details>
      <details><summary>知识 8–14 · 调骰与工人</summary>
        <ul>
          <li><strong>8</strong>　每名工人可将骰子增加或减少最多 2 点。</li>
          <li><strong>9</strong>　建造建筑时，可免费调 1 点。</li>
          <li><strong>10</strong>　建造船只或牲畜时，可免费调 1 点。</li>
          <li><strong>11</strong>　建造城堡、矿山或知识时，可免费调 1 点。</li>
          <li><strong>12</strong>　用骰子从货仓领取地块时，可免费调 1 点。</li>
          <li><strong>13</strong>　用招工行动时，额外获得 1 银币。</li>
          <li><strong>14</strong>　招工行动一次获得 4 名工人。13、14 号可同时生效。</li>
        </ul>
      </details>
      <details><summary>知识 15–26 · 终局得分</summary>
        <p><strong>15</strong>　每种曾经售出的货物得 3 分。</p>
        <p><strong>16–23</strong>　在自己的庄园中，每座与知识对应的建筑得 4 分。对应关系为 16 仓库、17 瞭望塔、18 木工作坊、19 教堂、20 集市、21 招待所、22 银行、23 市政厅。</p>
        <p><strong>24</strong>　庄园中每种不同的牲畜得 4 分。<br><strong>25</strong>　每枚已售货物得 1 分。<br><strong>26</strong>　每枚已领取的颜色奖牌得 2 分，大小均计。</p>
      </details>
    </section>`,
  score: `
    <section>
      <h3>完成区域时立即计分</h3>
      <p>庄园上预印的同色相邻格组成一个区域。填满该区域，立即获得面积分和阶段分。例如，在 B 阶段填满一座三格城镇，可得 6 ＋ 8 ＝ 14 分，同时照常使用最后一座建筑的效果。</p>
      <ul>
        <li><strong>面积分</strong>　区域大小 1 至 8 格，依次得 1、3、6、10、15、21、28、36 分。</li>
        <li><strong>阶段分</strong>　A、B、C、D、E 阶段依次加 10、8、6、4、2 分。</li>
        <li><strong>颜色奖牌</strong>　填满整个庄园内某一颜色的所有格子，可争夺该色奖牌。2、3、4 人局的首位分别获 5、6、7 分，第二位分别获 2、3、4 分。</li>
      </ul>
      <h3>第五阶段结束时</h3>
      <p>领取最后一次矿山收入后，把以下分数加到游戏中已经获得的总分上。</p>
      <ul>
        <li>每枚未售货物 1 分，每枚剩余银币 1 分。</li>
        <li>每两名剩余工人 1 分，余下单数工人舍去。</li>
        <li>结算庄园内的 15–26 号知识，启用白城堡时还结算 29 号。仍在预备区的六角地块得 0 分。</li>
      </ul>
      <p><strong>同分判定</strong>　先比较庄园空格数，空格较多者胜。仍然相同时，最终顺位轨道上行动较晚者胜。</p>
      <details><summary>采用的版本与规则来源</summary>
        <p>基础规则沿用 2011 年版，知识 15、26 的奖励分别为 3、2 分。知识 6 采用<a href="https://awakenrealms.com/images/download/CoB/CoB_Rulebook_285x210mm%20%5B28%20pages%5D.pdf#page=11" target="_blank" rel="noopener noreferrer">典藏版第 11 页</a>的规则。棋桌使用典藏版酒红色城堡。初版英文书的同分文字印反，按德文原版取空格较多者。</p>
        <p><a href="https://fgbradleys.com/wp-content/uploads/castles-of-burgundy-2011.pdf" target="_blank" rel="noopener noreferrer">2011 英文规则书</a> · <a href="https://www.yucata.de/en/Rules/CastlesOfBurgundy2#ch_13" target="_blank" rel="noopener noreferrer">庄园版图</a> · <a href="https://product-files.ravensburger.cloud/manuals/664462.pdf" target="_blank" rel="noopener noreferrer">扩展规则</a> · <a href="https://www.ggnf.de/spielanleitungen/burgen-von-burgund/burgen-von-burgund.pdf" target="_blank" rel="noopener noreferrer">德文原版规则书</a> · <a href="https://en.boardgamearena.com/gamepanel?game=castlesofburgundy" target="_blank" rel="noopener noreferrer">版本差异及同分勘误</a></p>
      </details>
    </section>`,
}

const tabs = [
  ['play', '如何游玩'],
  ['tiles', '地块图鉴'],
  ['score', '计分与胜负'],
]

export function guide(section = 'play', expansions) {
  const active = tabs.some(([key]) => key === section) ? section : 'play'
  const buttons = tabs
    .map(([key, title]) => {
      const selected = active === key
      return `<button type="button" class="${selected ? 'on' : ''}" data-cmd="guide:${key}" aria-pressed="${selected}">${title}</button>`
    })
    .join('')
  const inns = active === 'tiles' && expansions?.inns ? `
    <section><details><summary>本局旧版扩展 · 客栈</summary>
      <p>每阶段黑市增加 1 间客栈，未售出的保留。按正常购买规则花 2 银币购入。建造时可选任意颜色，仍须满足相邻和骰点要求，每个连通区域最多 1 间。</p>
      <p>客栈可填满颜色并争夺奖牌，不触发所占地形的效果或收入。该区域完成时按多 1 格计算面积分，最多按 8 格计。</p>
    </details></section>` : ''
  return `<div class="guide"><nav class="guide-tabs" aria-label="规则章节">${buttons}</nav>${rules[active]}${inns}</div>`
}
