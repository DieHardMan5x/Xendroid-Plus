/* Hub Multiplayer em três abas (MultiplayerScreen.kt, SystemLinkTab.kt, NetworkTab.kt,
   LiveRoomsTab.kt). Nada aqui fala com rede: salas, endereços e códigos são exemplos. */
'use strict';

Object.assign(NOTES, {
  mpid: ['app', 'A faixa da sua conta: quem joga, o estado do Xbox Live e a chave para ligar.'],
  mprooms: ['app', 'Salas abertas do servidor, por jogo. “Entrar e jogar” só aparece para um jogo que está na biblioteca.'],
  mpfriends: ['app', 'Criar sala é a ação principal; quem recebeu um convite usa “Colar e entrar”.'],
  mpmanual: ['app', 'Os códigos à mão e as opções avançadas ficam recolhidos.'],
  mpguard: ['app', 'Antes de jogar em rede, o app procura patches e plugins ativos que podem derrubar a partida.'],
  mpex: ['sim', 'Salas, anfitriões, endereços, códigos e o resultado do teste de rede são exemplos; nada sai deste navegador.'],
});

const MP = { open: {}, code: '', err: '', room: '', nat: null, guard: '4D5309C9', upnp: true, sl: false };
const mpCode = () => 'XD' + String(1000 + (hash('room' + S.gameId) % 9000));

function mpFold(id, title, body) {
  return `<section class="card" data-note="mpmanual"><button class="link mp-fold" data-act="mp-fold" data-v="${id}" data-k="mpf-${id}" aria-expanded="${!!MP.open[id]}">${ic(MP.open[id] ? 'chevD' : 'chevR', 16)} ${title}</button>${MP.open[id] ? body : ''}</section>`;
}
const mpSwitch = (t, sub, on, act, k) => `<div class="opt"><div><b>${t}</b><small>${sub}</small></div><button class="tg" role="switch" aria-checked="${on}" data-act="${act}" data-k="${k}" aria-label="${t}"></button></div>`;

function mpLiveHTML() {
  const p = activeProfile(), on = NET.mode === 2;
  const rooms = Object.entries(ROOMS).map(([gid, list]) => {
    const g = GBY[gid];
    return `<section class="card mp-title"><h3>${esc(g ? g.name : gid)}<span class="r">${g ? 'Instalado' : 'Não encontrado'}</span></h3>${list.map((r, i) => drow({ icon: 'globe', t: `${esc(r.host)}`, s: `${r.players}/${r.max} jogadores${r.pc ? ' · Cross-Play PC' : ''}`, acts: g ? `<button class="btn sm primary" data-act="mp-join" data-gid="${g.id}" data-k="mpj-${g.id}-${i}">${ic('play', 14)} Entrar e jogar</button>` : '' })).join('')}</section>`;
  }).join('');
  return `<div class="stack">
    <section class="card" data-note="mpid"><h3>${ic('user', 15)} Sua conta</h3><div class="row">${avatarImg(p, '')}<b>${esc(p.tag)}</b><span class="badge ${on ? 'ok' : NET.mode === 1 ? 'warn' : ''}">${on ? 'Xbox Live pronto' : NET.mode === 1 ? 'System Link / LAN' : 'Offline'}</span></div>
      ${mpSwitch('Ativar Xbox Live', 'Conecta ao Xenia-WebServices para pareamento Xbox Live, placares e salas online.', on, 'mp-live', 'mp-live')}
      <p class="note">${on ? 'https://netplay.example.org · 42 ms' : 'https://netplay.example.org · sem resposta'}</p></section>
    <div data-note="mprooms"><span data-note="mpex"></span><div class="row"><h4 class="gh">Salas abertas</h4><span class="sp"></span><button class="btn sm ghost" data-act="toast" data-msg="No app, busca de novo as salas no servidor." data-k="mp-refresh">${ic('refresh', 15)} Atualizar</button></div><div class="stack">${rooms || '<p class="note">Nenhuma sessão online aberta encontrada neste servidor agora.</p>'}</div></div>
    ${mpFold('server', 'Avançado do servidor Live', `<label class="fld"><span>URL do servidor API</span><input class="txt plain wide" type="text" value="https://netplay.example.org" data-k="mp-api" autocomplete="off" spellcheck="false"></label>
      <div class="row"><button class="btn sm" data-act="toast" data-msg="No app, testa o servidor e mostra o IP público e a latência." data-k="mp-test">Testar Conexão</button><button class="btn sm ghost" data-act="toast" data-msg="No app, guarda o endereço na lista de servidores." data-k="mp-save">Salvar na Lista</button></div>
      ${mpSwitch('Redirecionamento UPnP', 'Mapeia portas automaticamente em roteadores compatíveis.', MP.upnp, 'mp-upnp', 'mp-upnp')}`)}
  </div>`;
}

function mpLinkHTML() {
  const g = curGame();
  return `<div class="stack">
    <section class="card" data-note="mpfriends"><h3>${ic('wifi', 15)} Jogar com amigos</h3>
      <div class="row"><button class="btn sm ghost" data-act="mp-pick" data-k="mp-pick">Jogo: ${esc(g.name)}</button></div>
      <div class="row"><button class="btn ${MP.room ? '' : 'primary'}" data-act="mp-create" data-k="mp-create"${MP.room ? '' : ' data-autofocus'}>Criar sala</button><button class="btn ghost" data-act="mp-paste" data-k="mp-paste">Colar e entrar</button></div>
      <label class="fld"><span>Convite ou resposta</span><input class="txt plain wide" id="mp-code" type="text" maxlength="64" placeholder="Cole o código ou link recebido" value="${esc(MP.code)}" data-k="mp-code" autocomplete="off" spellcheck="false"></label>
      ${MP.err ? `<p class="errline">${ic('warn', 15)} ${MP.err}</p>` : ''}
      <div class="row"><button class="btn sm primary" data-act="mp-connect" data-k="mp-connect">Conectar</button>${MP.room ? `<button class="btn sm ghost" data-act="mp-copy" data-k="mp-copy">Copiar código</button><button class="btn sm ghost" data-act="mp-copy" data-k="mp-link">Copiar link</button>` : ''}</div></section>
    <section class="card"><h3>${ic('bolt', 15)} Conexão</h3>${MP.room ? `<p class="okline">${ic('checkC', 16)} Sala ${MP.room} criada</p>` : '<p class="note">Nenhuma sessão ativa.</p>'}</section>
    <section class="card"><h3>${ic('wifi', 15)} Rede Local, Hotspot e VPN</h3><p class="note">Jogo local zero-config via Wi-Fi, Hotspot Wi-Fi do Android (ancoragem), Ethernet ou pares VPN.</p>
      ${mpSwitch('Ativar System Link', 'Habilita a rede System Link ao iniciar um jogo.', MP.sl, 'mp-sl', 'mp-sl')}
      <p class="note">Endereços locais detectados</p><p class="path">wlan0 · 192.0.2.10</p>
      <label class="fld"><span>Outros consoles (IPs da VPN)</span><input class="txt plain wide" type="text" placeholder="192.0.2.20, 192.0.2.21" data-k="mp-peers" autocomplete="off" spellcheck="false"></label></section>
    ${mpFold('manual', 'Trocar códigos à mão', `<div class="row"><button class="btn sm" data-act="mp-create" data-k="mp-offer">Gerar código de convite</button><button class="btn sm ghost" data-act="mp-preview" data-k="mp-preview">Gerar código de teste</button></div><p class="note">Só para teste. Para jogar, gere o código com o jogo aberto.</p>`)}
    ${mpFold('adv', 'Avançado (Worker, relay, portas)', `${mpSwitch('Mapeamento de portas UPnP (System Link)', 'Tenta abrir portas automaticamente via UPnP IGD no roteador ao iniciar System Link P2P.', MP.upnp, 'mp-upnp', 'mp-upnp2')}
      <label class="fld"><span>Código da sala (1–8 letras/números)</span><input class="txt plain" type="text" maxlength="8" placeholder="HALO3" data-k="mp-room" autocomplete="off" spellcheck="false"></label>
      <label class="fld"><span>Servidor relay (host:porta)</span><input class="txt plain wide" type="text" placeholder="relay.example.com:30740" data-k="mp-relay" autocomplete="off" spellcheck="false"></label>
      <div class="row"><button class="btn sm primary" data-act="mp-create" data-k="mp-relaymk">Criar sala no relay</button><button class="btn sm ghost" data-act="mp-copy" data-k="mp-inv">Copiar convite</button></div>`)}
  </div>`;
}

function mpNetHTML() {
  const g = GBY[MP.guard] || curGame();
  const patches = g.patches.filter(e => PON[g.id].has(e.id)).map(e => e.n);
  return `<div class="stack">
    <section class="card"><h3>${ic('shield', 15)} Teste de rede</h3><p class="note">Verifica se a sua rede aceita partidas diretas com outros jogadores.</p>
      <div class="row"><button class="btn sm primary" data-act="mp-nat" data-k="mp-nat" data-autofocus>Testar rede</button></div>
      ${MP.nat ? `<p class="okline">${ic('checkC', 16)} NAT Moderado (Cone — Hole Punching suportado)</p><p class="note">IPv6 P2P indisponível (somente IPv4)</p>` : ''}</section>
    <section class="card" data-note="mpguard"><h3>${ic('patch', 15)} Compatibilidade do jogo</h3><p class="note">Procura patches, plugins e atualizações que podem derrubar a partida.</p>
      <div class="row"><button class="btn sm ghost" data-act="mp-guard" data-k="mp-guard">Jogo: ${esc(g.name)}</button></div>
      ${patches.length ? `<p class="warnline">${ic('warn', 15)} Patches ativos (${esc(patches.join(', '))}) podem causar desync de física/FPS ou desconexão no multiplayer.</p>` : `<p class="okline">${ic('checkC', 16)} Pronto para multiplayer: nenhum patch ou plugin propenso a desync está ativo.</p>`}
      <div class="row"><button class="btn sm" data-act="mp-prepare" data-gid="${g.id}" data-k="mp-prepare">Preparar jogo para multiplayer</button></div>
      <p class="note">${patches.length ? 'Liga as atualizações de título e abre o jogo sem patches desta vez.' : 'Liga a rede e as atualizações de título e abre o jogo.'}</p></section>
  </div>`;
}

const mpNext = key => { const ids = GAMES.filter(g => !g.fictional).map(g => g.id); return ids[(ids.indexOf(key) + 1) % ids.length]; };
action('mp-fold', el => { MP.open[el.dataset.v] = !MP.open[el.dataset.v]; render(); });
action('mp-live', () => { NET.mode = NET.mode === 2 ? 0 : 2; render(); });
action('mp-sl', () => { MP.sl = !MP.sl; render(); });
action('mp-upnp', () => { MP.upnp = !MP.upnp; render(); });
action('mp-pick', () => { S.gameId = mpNext(curGame().id); MP.room = ''; render(); });
action('mp-guard', () => { MP.guard = mpNext(MP.guard); render(); });
action('mp-create', () => { MP.room = mpCode(); MP.err = ''; toast(`Sala ${MP.room} criada`); });
action('mp-preview', () => toast('Só para teste. Para jogar, gere o código com o jogo aberto.'));
action('mp-paste', () => { MP.code = 'XDP2O:EXEMPLO'; MP.err = ''; render(); });
action('mp-connect', () => { const ok = /^(XDP2[OA]:|xendroid:\/\/join)/i.test(MP.code.trim()); MP.err = ok ? '' : 'Informe um token XDP2O:, XDP2A: ou link xendroid://join válido.'; if (ok) toast('Sinal P2P remoto aplicado!'); else render(); });
action('mp-copy', () => toast('Convite copiado para a área de transferência'));
action('mp-nat', () => { MP.nat = true; render(); });
action('mp-join', el => { ACT.play({ dataset: { gid: el.dataset.gid } }); });
action('mp-prepare', el => { ACT.play({ dataset: { gid: el.dataset.gid } }); });
action('input:mp-code', el => { MP.code = el.value; });

screen('multiplayer', {
  title: 'Multiplayer', secKey: 'multiplayer', globalScope: true,
  render() {
    const n = roomTotal();
    return sectioned({ key: 'multiplayer', title: 'Multiplayer', sub: 'Xbox Live, System Link e teste de rede', plainSub: true, icon: 'wifi', sections: [
      { id: 'live', t: 'Xbox Live', icon: 'globe', n: n || '', title: 'Xbox Live', body: mpLiveHTML },
      { id: 'link', t: 'System Link', icon: 'wifi', title: 'System Link', body: mpLinkHTML },
      { id: 'net', t: 'Rede', icon: 'shield', title: 'Rede', body: mpNetHTML },
    ] });
  },
});
