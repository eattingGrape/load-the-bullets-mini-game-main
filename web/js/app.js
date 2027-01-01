/* 正式 SPA：仅发送协议动作并展示服务端状态，不在客户端结算游戏规则。 */
(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const ACT_LABELS = Object.freeze({
    RELOAD: '装弹',
    GUN: '开枪',
    BOMB: '炸弹',
    SHIELD: '防御',
    SHIELD_BOMB: '防炸弹'
  });
  const MODE_LABELS = Object.freeze({ DUEL: '双人对决', MULTI: '多人乱斗' });
  const VIEW_IDS = Object.freeze({
    auth: 'view-auth',
    lobby: 'view-lobby',
    duelMatch: 'view-match-duel',
    room: 'view-room',
    game: 'view-game',
    result: 'view-result',
    leaderboard: 'view-leaderboard'
  });
  const REASON_LABELS = Object.freeze({
    NORMAL: '对局已分胜负',
    DISCONNECT: '对手断线离场，本场提前结束',
    ALL_DEAD: '全员同归于尽，无人获胜',
    AI_LAST: '人机最后存活，无人获胜'
  });
  const ROOM_STATE_LABELS = Object.freeze({
    WAITING: '等待加入',
    PLAYING: '对局中',
    FINISHED: '已结束'
  });

  const state = {
    view: 'auth',
    authMode: 'login',
    authPending: false,
    pid: null,
    name: '',
    match: null,
    room: null,
    preview: null,
    game: null,
    result: null,
    resultPending: false,
    leaderboard: { mode: 'DUEL', period: 'DAILY', entries: [], date: '', loading: false, message: '' },
    toastTimer: null,
    bannerTimer: null,
    scorePulseTimer: null,
    setBreakTimer: null,
    roomNoticeTimer: null
  };

  const scheme = location.protocol === 'https:' ? 'wss' : 'ws';
  const connection = new CowboyConnection(scheme + '://' + (location.host || 'localhost') + '/ws');

  function node(tag, className, text) {
    const element = document.createElement(tag);
    if (className) element.className = className;
    if (text !== undefined && text !== null) element.textContent = String(text);
    return element;
  }

  function text(id, value) {
    $(id).textContent = value === undefined || value === null ? '' : String(value);
  }

  function message(id, value, isError) {
    const element = $(id);
    element.textContent = value || '';
    element.classList.toggle('is-error', Boolean(isError));
  }

  function serverMessage(payload, fallback) {
    return payload && typeof payload.msg === 'string' && payload.msg ? payload.msg : fallback;
  }

  function notify(value, isError) {
    const toast = $('toast');
    if (state.toastTimer) clearTimeout(state.toastTimer);
    toast.textContent = value || '';
    toast.classList.toggle('is-error', Boolean(isError));
    toast.hidden = !value;
    if (value) {
      state.toastTimer = setTimeout(() => {
        toast.hidden = true;
        toast.textContent = '';
      }, isError ? 6500 : 4000);
    }
  }

  function showView(name) {
    const changed = state.view !== name;
    state.view = name;
    Object.entries(VIEW_IDS).forEach(([key, id]) => {
      $(id).hidden = key !== name;
    });
    if (changed) window.scrollTo(0, 0);
  }

  function closeDialog(dialog) {
    if (dialog && dialog.open) dialog.close();
  }

  function closeGameDialogs() {
    closeDialog($('target-dialog'));
    closeDialog($('room-preview-dialog'));
    closeDialog($('death-dialog'));
  }

  function samePid(left, right) {
    return left !== null && left !== undefined && right !== null && right !== undefined && Number(left) === Number(right);
  }

  function modeLabel(mode) {
    return MODE_LABELS[mode] || String(mode || '未知模式');
  }

  function actLabel(act) {
    return ACT_LABELS[act] || String(act || '未知动作');
  }

  function playersOf(game) {
    return game && Array.isArray(game.players) ? game.players : [];
  }

  function selfPlayer() {
    return playersOf(state.game).find((player) => samePid(player.pid, state.pid)) || null;
  }

  function playerName(pid, extraPlayers) {
    const sources = [playersOf(state.game), Array.isArray(extraPlayers) ? extraPlayers : []];
    for (const players of sources) {
      const found = players.find((player) => samePid(player.pid, pid));
      if (found) return String(found.name || ('牛仔' + String(pid)));
    }
    if (state.result && Array.isArray(state.result.kill_ranking)) {
      const found = state.result.kill_ranking.find((player) => samePid(player.pid, pid));
      if (found) return String(found.name || ('牛仔' + String(pid)));
    }
    return samePid(pid, state.pid) && state.name ? state.name : '牛仔' + String(pid);
  }

  function setConnectionStatus(kind, label) {
    const element = $('connection-state');
    element.className = 'connection-state is-' + kind;
    element.textContent = label;
    document.querySelectorAll('#login-form button[type="submit"], #register-form button[type="submit"]').forEach((button) => {
      button.disabled = kind !== 'online' || state.authPending;
    });
    if (state.game) renderActionButtons();
  }

  function switchAuth(mode, notice) {
    state.authMode = mode;
    const login = mode === 'login';
    $('login-form').hidden = !login;
    $('register-form').hidden = login;
    $('tab-login').classList.toggle('is-active', login);
    $('tab-register').classList.toggle('is-active', !login);
    $('tab-login').setAttribute('aria-selected', String(login));
    $('tab-register').setAttribute('aria-selected', String(!login));
    message('login-message', login ? notice || '' : '', false);
    message('register-message', login ? '' : notice || '', false);
  }

  function renderLobby() {
    text('lobby-name', state.name || '—');
    text('lobby-pid', state.pid === null ? '' : '编号 ' + state.pid);
    if (document.activeElement !== $('rename-name')) $('rename-name').value = state.name || '';
  }

  function enterLobby(notice, isError) {
    closeGameDialogs();
    stopSetBreakCountdown();
    state.match = null;
    state.room = null;
    state.preview = null;
    state.game = null;
    state.result = null;
    state.resultPending = false;
    showView('lobby');
    renderLobby();
    const renamePanel = $('rename-panel');
    if (renamePanel) renamePanel.hidden = true;
    const renameToggle = $('toggle-rename');
    if (renameToggle) {
      renameToggle.setAttribute('aria-expanded', 'false');
      renameToggle.textContent = '更换展示昵称';
    }
    message('lobby-message', '', false);
    announceRoomNotice('');
    showRoundBanner('');
    if (notice) message('lobby-message', notice, Boolean(isError));
  }

  function resetAfterDisconnect() {
    closeGameDialogs();
    stopSetBreakCountdown();
    state.authPending = false;
    state.pid = null;
    state.name = '';
    state.match = null;
    state.room = null;
    state.preview = null;
    state.game = null;
    state.result = null;
    state.resultPending = false;
    $('login-form').reset();
    $('register-form').reset();
    switchAuth('login');
    showView('auth');
    message('login-message', '连接已断开，请刷新页面重新进入小镇', true);
  }

  function startMatch(mode, withBot) {
    if (!connection.isOpen) {
      message(state.view === 'duelMatch' ? 'duel-match-message' : 'lobby-message', '尚未连接，请稍后再试', true);
      return;
    }
    const fields = { mode };
    if (withBot) fields.bot = true;
    if (!connection.send('MATCH', fields)) return;
    if (withBot && state.view !== 'duelMatch') {
      // 大厅点“直接对战人机”：不切等待页，等开局消息直接进入对局。
      message('lobby-message', '正在安排人机对局…', false);
      return;
    }
    state.match = {
      mode,
      waitingCount: null,
      deadlineMs: Date.now() + 30000,
      clockOffset: 0,
      cancelPending: false,
      botPending: Boolean(withBot),
      status: withBot ? '正在安排人机对局…' : '正在寻找对手…'
    };
    showView('duelMatch');
    renderMatch();
  }

  function sendRoomBot(op, pid) {
    const fields = { op };
    if (op === 'REMOVE') fields.pid = pid;
    if (!connection.send('ROOM_BOT', fields)) return message('room-message', '连接不可用，无法管理人机', true);
    message('room-message', op === 'ADD' ? '正在添加人机…' : '正在移除人机…', false);
  }

  function renderMatch() {
    if (!state.match) return;
    const match = state.match;
    text('duel-match-status', match.status || '正在寻找对手…');
    const messageId = 'duel-match-message';
    if (!$(messageId).textContent) message(messageId, '', false);
    document.querySelectorAll('.cancel-match').forEach((button) => {
      if (button.dataset.mode === match.mode) button.disabled = match.cancelPending || !connection.isOpen;
    });
    $('duel-bot-now').disabled = match.botPending || match.cancelPending || !connection.isOpen;
  }

  function announceRoomNotice(value) {
    if (state.roomNoticeTimer) {
      clearTimeout(state.roomNoticeTimer);
      state.roomNoticeTimer = null;
    }
    if (!value) return;
    message('room-message', value, false);
    state.roomNoticeTimer = setTimeout(() => {
      const element = $('room-message');
      if (element && element.textContent === value) message('room-message', '', false);
      state.roomNoticeTimer = null;
    }, 5000);
  }

  function showRoundBanner(value) {
    const banner = $('round-banner');
    if (!banner) return;
    if (state.bannerTimer) clearTimeout(state.bannerTimer);
    banner.textContent = value || '';
    banner.hidden = !value;
    banner.classList.remove('is-visible');
    if (!value) return;
    void banner.offsetWidth;
    banner.classList.add('is-visible');
    state.bannerTimer = setTimeout(() => {
      banner.hidden = true;
      banner.textContent = '';
      banner.classList.remove('is-visible');
    }, 1200);
  }

  function roomMemberChanges(previous, room) {
    if (!previous || !Array.isArray(previous.players) || !Array.isArray(room.players)) return '';
    if (previous.code !== room.code) return '';
    if (!previous.players.some((player) => samePid(player.pid, state.pid))) return '';
    const joined = room.players
      .filter((player) => !samePid(player.pid, state.pid) && !previous.players.some((old) => samePid(old.pid, player.pid)))
      .map((player) => player.name || '新成员');
    const left = previous.players
      .filter((player) => !samePid(player.pid, state.pid) && !room.players.some((now) => samePid(now.pid, player.pid)))
      .map((player) => player.name || '成员');
    const parts = [];
    if (joined.length) parts.push(joined.join('、') + ' 加入房间');
    if (left.length) parts.push(left.join('、') + ' 离开房间');
    return parts.join('；');
  }

  function acceptRoom(room) {
    if (!room || typeof room !== 'object') return;
    const notice = roomMemberChanges(state.room, room);
    state.match = null;
    state.room = room;
    state.preview = null;
    closeDialog($('room-preview-dialog'));
    if (state.game && room.state !== 'WAITING') return;
    showView('room');
    message('room-message', '', false);
    renderRoom();
    if (notice) announceRoomNotice(notice);
  }

  function renderRoom() {
    const room = state.room;
    if (!room) return;
    const players = Array.isArray(room.players) ? room.players : [];
    const isHost = samePid(room.host, state.pid);
    const minimum = room.mode === 'DUEL' ? 2 : 3;
    const enough = players.length >= minimum && players.length <= Number(room.max_players || 10);

    text('room-mode', modeLabel(room.mode));
    text('room-code', room.code || '----');
    text('room-count', players.length + ' / ' + String(room.max_players || '—'));
    const list = $('room-players');
    list.replaceChildren();
    players.forEach((player) => {
      const item = node('div', 'room-player');
      const identity = node('div', 'room-player-name');
      const title = node('div', 'room-player-title');
      title.append(node('span', '', player.name || '未命名牛仔'));
      if (player.is_bot) title.append(node('small', 'bot-chip', '人机'));
      identity.append(title);
      const badges = node('div', 'player-badges');
      if (samePid(player.pid, room.host)) badges.append(node('span', 'badge badge-gold', '房主'));
      if (player.offline) badges.append(node('span', 'badge badge-red', '离线'));
      if (samePid(player.pid, state.pid)) badges.append(node('span', 'badge', '你'));
      item.append(identity, badges);
      if (isHost && room.state === 'WAITING' && player.is_bot) {
        const remove = node('button', 'button button-ghost room-bot-remove', '移除');
        remove.type = 'button';
        remove.disabled = !connection.isOpen;
        remove.addEventListener('click', () => sendRoomBot('REMOVE', player.pid));
        item.append(remove);
      }
      list.append(item);
    });

    const canManageBots = isHost && room.state === 'WAITING';
    $('room-add-bot').hidden = !canManageBots;
    $('room-add-bot').disabled = !canManageBots || players.length >= Number(room.max_players || 10) || !connection.isOpen;
    $('start-game').hidden = !isHost;
    $('start-game').disabled = !enough || room.state !== 'WAITING' || !connection.isOpen;
    $('start-game').textContent = enough ? '房主开始游戏' : '人数不足，等待成员';
    $('leave-room').disabled = !connection.isOpen;
    text('room-waiting-copy', isHost
      ? enough
        ? '人数已满足，可开始游戏。'
        : room.mode === 'DUEL' ? '等待对手加入…' : '至少 3 人才能开始，可添加人机或等待牛仔加入。'
      : '等待房主开始游戏…');
  }

  function openRoomPreview(payload) {
    state.preview = payload;
    text('preview-code', payload.code || '—');
    text('preview-mode', modeLabel(payload.mode));
    text('preview-host', payload.host_name || '—');
    text('preview-count', String(payload.player_count) + ' / ' + String(payload.max_players));
    text('preview-state', ROOM_STATE_LABELS[payload.state] || '—');
    message('preview-message', '', false);
    $('preview-join').disabled = payload.state !== 'WAITING' || !connection.isOpen;
    if (!$('room-preview-dialog').open) $('room-preview-dialog').showModal();
  }

  function newGame(payload) {
    return {
      mode: payload.mode,
      roomCode: payload.room_code || '',
      players: Array.isArray(payload.players) ? payload.players : [],
      scores: null,
      roundNo: null,
      setNo: null,
      phase: 'waiting',
      locked: true,
      deadlineMs: null,
      clockOffset: 0,
      requestedAct: null,
      effectiveAct: null,
      warning: '',
      submitError: '',
      reveal: null,
      showAllActions: false,
      offlineNotices: [],
      selectedAct: null,
      selectedTarget: null,
      submittedThisRound: false,
      autoSubmitArmed: false,
      spectateExitPending: false,
      setBreakDeadline: 0,
      deathModalShown: false
    };
  }

  function ensureGame(mode) {
    if (!state.game) state.game = newGame({ mode, players: [] });
    return state.game;
  }

  function canSubmitAction() {
    const self = selfPlayer();
    return Boolean(state.game && state.game.phase === 'choosing' && !state.game.locked && self && self.alive === true && connection.isOpen);
  }

  function actionAvailability(act) {
    const self = selfPlayer();
    if (!canSubmitAction()) return { ok: false, reason: '' };
    const ammo = self ? Number(self.ammo) : 0;
    if (act === 'GUN' && !(Number.isFinite(ammo) && ammo >= 1)) return { ok: false, reason: '弹药不足' };
    if (act === 'BOMB' && !(Number.isFinite(ammo) && ammo >= 5)) return { ok: false, reason: '弹药不足' };
    return { ok: true, reason: '' };
  }

  function mainHintFor(game) {
    if (game.warning) return { text: game.warning, tone: 'warning' };
    if (game.submitError) return { text: game.submitError, tone: 'error' };
    const settled = game.reveal && game.reveal.match_over === true
      ? '本场结束，正在结算战绩…'
      : '本轮战报已揭晓，等待下一轮';
    if (game.phase === 'result') return { text: settled, tone: 'wait' };
    const submitted = game.effectiveAct || game.requestedAct;
    if (game.phase === 'submitted' || (game.phase === 'choosing' && game.locked)) {
      return {
        text: (submitted ? '已提交' + actLabel(submitted) + ' · ' : '') + '等待其他牛仔出招…',
        tone: 'wait'
      };
    }
    if (canSubmitAction()) {
      const act = game.selectedAct;
      if (!act) return { text: '选择本回合动作，确认后才会提交', tone: 'idle' };
      const targetMode = game.mode === 'MULTI' && act === 'GUN';
      if (targetMode) {
        return game.selectedTarget === null
          ? { text: '已预选开枪 · 请在目标层选择目标', tone: 'picked' }
          : { text: '已预选开枪 → ' + playerName(game.selectedTarget) + ' · 点击「确认开枪」', tone: 'picked' };
      }
      return { text: '已预选' + actLabel(act) + ' · 点击「确认出击」，再点一次取消', tone: 'picked' };
    }
    const self = selfPlayer();
    if (game.mode === 'MULTI' && self && self.alive === false) {
      return { text: '等待其他牛仔出招…', tone: 'muted' };
    }
    if (game.phase === 'choosing' || game.phase === 'waiting' || game.phase === 'spectate') {
      return { text: '等待本轮开始…', tone: 'muted' };
    }
    return { text: '等待其他牛仔出招…', tone: 'muted' };
  }

  function renderActionHint() {
    const game = state.game;
    const hint = $('action-hint');
    const confirm = $('confirm-action');
    if (!game || !hint || !confirm) return;
    const info = mainHintFor(game);
    hint.textContent = info.text;
    hint.className = 'action-hint is-' + info.tone;
    const selecting = canSubmitAction();
    const targetMode = game.mode === 'MULTI' && game.selectedAct === 'GUN';
    confirm.hidden = targetMode;
    confirm.disabled = !selecting || !game.selectedAct;
  }

  function renderActionButtons() {
    const game = state.game;
    if (!game) return;
    const self = selfPlayer();
    const selecting = canSubmitAction();
    document.querySelectorAll('.action-button').forEach((button) => {
      const act = button.dataset.act;
      const availability = actionAvailability(act);
      button.disabled = !availability.ok;
      button.classList.toggle('is-selected', availability.ok && game.selectedAct === act);
      button.classList.toggle('is-locked', !availability.ok && !availability.reason);
      const label = button.querySelector('small');
      if (label) {
        if (!button.dataset.code) button.dataset.code = label.textContent;
        label.textContent = availability.ok ? button.dataset.code : availability.reason || button.dataset.code;
      }
      if (act === 'BOMB') {
        const ready = Boolean(self && self.alive === true && Number(self.ammo) >= 5);
        button.classList.toggle('is-ready', ready);
      }
    });
    const dock = document.querySelector('.action-dock');
    if (dock) dock.classList.toggle('is-locked', !selecting);
    text('my-ammo', self && self.ammo !== undefined ? self.ammo : '—');
    $('bomb-ready').hidden = !(self && self.alive === true && Number(self.ammo) >= 5);
    renderActionHint();
  }

  function clearSelection() {
    const game = state.game;
    if (!game) return;
    game.selectedAct = null;
    game.selectedTarget = null;
    closeDialog($('target-dialog'));
  }

  function selectAction(act) {
    const game = state.game;
    if (!game || !canSubmitAction()) return;
    if (game.selectedAct === act) {
      clearSelection();
      renderGame();
      return;
    }
    const availability = actionAvailability(act);
    if (!availability.ok) return;
    game.selectedAct = act;
    game.selectedTarget = null;
    if (act === 'GUN' && game.mode === 'MULTI') openTargetDialog();
    renderGame();
  }

  function ammoDots(ammo) {
    const wrap = node('span', 'ammo-dots');
    const count = Number.isFinite(Number(ammo)) ? Math.max(0, Math.floor(Number(ammo))) : 0;
    wrap.setAttribute('aria-label', '弹药 ' + String(count));
    const shown = Math.min(count, 10);
    if (shown === 0) wrap.append(node('span', 'ammo-dot is-empty'));
    for (let index = 0; index < shown; index += 1) wrap.append(node('span', 'ammo-dot is-filled'));
    if (count > 10) wrap.append(node('span', 'ammo-more', '…'));
    return wrap;
  }

  function playerStatus(player) {
    if (player.left) return { text: '已退出观战', cls: 'is-left' };
    if (player.alive !== true) return { text: '出局', cls: 'is-out' };
    if (player.offline) return { text: '离线 · 人机接管', cls: 'is-offline' };
    return { text: '存活', cls: 'is-alive' };
  }

  function buildPlayerCard(player, game) {
    const self = samePid(player.pid, state.pid);
    const classes = ['player-card'];
    if (self) classes.push('is-self');
    if (player.alive !== true) classes.push('is-out');
    if (player.offline) classes.push('is-offline');
    if (player.left) classes.push('is-left');
    const card = node('article', classes.join(' '));

    const heading = node('div', 'player-name');
    const nameWrap = node('span', 'player-name-text');
    nameWrap.append(node('span', 'player-name-main', player.name || '未命名牛仔'));
    if (player.is_bot) nameWrap.append(node('span', 'bot-chip', '人机'));
    heading.append(nameWrap);
    if (game.mode === 'DUEL') heading.append(node('span', 'role-tag', self ? '你' : '对手'));
    else if (self) heading.append(node('span', 'role-tag', '你'));
    card.append(heading);

    const status = playerStatus(player);
    const statusRow = node('div', 'player-status-row');
    const statusEl = node('span', 'player-status ' + status.cls);
    statusEl.append(node('span', 'status-dot'), node('span', '', status.text));
    statusRow.append(statusEl);
    card.append(statusRow);

    const stats = node('div', 'player-stats');
    const ammoWrap = node('div', 'player-ammo');
    ammoWrap.append(node('span', 'stat-label', '弹药'), ammoDots(player.ammo));
    stats.append(ammoWrap);
    if (game.mode === 'MULTI') {
      const kills = node('div', 'player-kills');
      kills.append(node('span', 'stat-label', '击杀'), node('strong', '', player.kills === undefined ? '—' : player.kills));
      stats.append(kills);
    }
    card.append(stats);
    return card;
  }

  function renderPlayers() {
    const game = state.game;
    const list = $('game-players');
    if (!game || !list) return;
    const players = playersOf(game);
    list.replaceChildren();
    list.className = 'player-grid ' + (game.mode === 'DUEL' ? 'stage-duel' : 'stage-multi');
    if (game.mode === 'DUEL') {
      const self = players.find((player) => samePid(player.pid, state.pid)) || players[0] || null;
      const opponent = players.find((player) => self && !samePid(player.pid, self.pid)) || null;
      if (self) list.append(buildPlayerCard(self, game));
      const divider = node('div', 'duel-vs');
      divider.setAttribute('aria-hidden', 'true');
      divider.append(node('span', '', '对决'));
      list.append(divider);
      if (opponent) list.append(buildPlayerCard(opponent, game));
      return;
    }
    const ordered = players.slice().sort((left, right) => {
      const leftSelf = samePid(left.pid, state.pid) ? 0 : 1;
      const rightSelf = samePid(right.pid, state.pid) ? 0 : 1;
      return leftSelf - rightSelf;
    });
    ordered.forEach((player) => list.append(buildPlayerCard(player, game)));
  }

  function renderOfflineNotices() {
    const container = $('offline-notices');
    if (!container) return;
    container.replaceChildren();
    container.hidden = true;
  }

  function revealName(pid, mode) {
    if (samePid(pid, state.pid)) return '你';
    if (mode === 'DUEL') return '对手';
    const name = playerName(pid);
    const found = playersOf(state.game).find((player) => samePid(player.pid, pid));
    return found && found.is_bot && !name.includes('人机') ? name + '（人机）' : name;
  }

  function revealPlayerLabel(pid, mode) {
    const name = playerName(pid);
    if (samePid(pid, state.pid)) return name + '（你）';
    if (mode === 'DUEL') return name + '（对手）';
    return name;
  }

  function actionsByPid(list) {
    const map = new Map();
    (Array.isArray(list) ? list : []).forEach((action) => {
      if (action && action.pid !== undefined && action.pid !== null) map.set(String(action.pid), action);
    });
    return map;
  }

  function actionForPid(map, pid) {
    if (!map || pid === undefined || pid === null) return null;
    return map.get(String(pid)) || null;
  }

  function fallbackText(action, mode) {
    if (!action || !action.warning) return '';
    const name = revealName(action.pid, mode);
    const requested = actLabel(action.requested_act || action.act);
    const effective = actLabel(action.act);
    if (action.warning === 'LOW_AMMO_RELOAD') {
      return name + ' 本想' + requested + '，但弹药不足 → 自动改为' + effective;
    }
    if (action.warning === 'INVALID_TARGET_SHIELD') {
      return name + ' 本想' + requested + '，但目标无效 → 自动改为' + effective;
    }
    return name + ' 的' + requested + ' 未能生效 → 自动改为' + effective;
  }

  function makeFallbackContext(game, actionMap) {
    const shown = new Set();
    return {
      attachFallback(parent, pid) {
        if (pid === undefined || pid === null) return;
        const action = actionForPid(actionMap, pid);
        if (!action || !action.warning) return;
        const key = String(pid);
        if (shown.has(key)) return;
        shown.add(key);
        parent.append(node('small', 'action-fallback', fallbackText(action, game.mode)));
      }
    };
  }

  function buildActionRow(action, game, fallbackContext) {
    const row = node('div', 'action-reveal');
    const copy = node('div');
    copy.append(node('p', '', revealPlayerLabel(action.pid, game.mode) + '：' + actLabel(action.act)));
    if (action.target !== undefined && action.target !== null) {
      copy.append(node('small', 'action-target', '目标：' + revealName(action.target, game.mode)));
    }
    if (fallbackContext) fallbackContext.attachFallback(copy, action.pid);
    const effectClass = Object.prototype.hasOwnProperty.call(ACT_LABELS, action.act) ? action.act : 'NONE';
    const effect = node('span', 'action-effect ' + effectClass);
    effect.setAttribute('aria-hidden', 'true');
    row.append(copy, effect);
    return row;
  }

  function eventText(event, mode) {
    const attacker = revealName(event.attacker, mode);
    const target = revealName(event.target, mode);
    if (event.attack === 'GUN') {
      if (event.verdict === 'KILL') return attacker + ' 对 ' + target + ' 开枪，命中 → ' + target + ' 死亡';
      if (event.verdict === 'BOTH') return attacker + ' 与 ' + target + ' 同归于尽（' + attacker + ' 开枪、' + target + ' 炸弹）';
      if (event.verdict === 'BLOCK') return attacker + ' 对 ' + target + ' 开枪，被 ' + target + ' 的防御挡住';
      if (event.verdict === 'DRAW') return attacker + ' 与 ' + target + ' 互射，子弹抵消，双方存活';
      return attacker + ' 对 ' + target + ' 开枪（' + String(event.verdict || '未知') + '）';
    }
    if (event.verdict === 'KILL') return attacker + ' 的炸弹命中 ' + target + ' → ' + target + ' 死亡';
    if (event.verdict === 'BLOCK') return attacker + ' 的炸弹被 ' + target + ' 的防炸弹挡住';
    if (event.verdict === 'DRAW') return attacker + ' 与 ' + target + ' 都放炸弹，互不伤害';
    if (event.verdict === 'BOTH') return attacker + ' 与 ' + target + ' 同归于尽';
    return attacker + ' 的炸弹对 ' + target + ' 生效（' + String(event.verdict || '未知') + '）';
  }

  function lineTone(pids, harmful) {
    if ((pids || []).some((pid) => samePid(pid, state.pid))) return 'self';
    return harmful ? 'damage' : 'block';
  }

  function eventMeta(event) {
    let icon = event.attack === 'BOMB' ? 'bomb' : 'gun';
    if (event.verdict === 'BLOCK') icon = 'shield';
    const harmful = event.verdict === 'KILL' || event.verdict === 'BOTH';
    return {
      icon,
      tone: lineTone([event.attacker, event.target], harmful)
    };
  }

  function displayedEventLines(events, mode) {
    const lines = [];
    const seenBombMutual = new Set();
    (Array.isArray(events) ? events : []).forEach((event) => {
      if (!event) return;
      if (event.attack === 'BOMB' && event.verdict === 'DRAW') {
        const key = [String(event.attacker), String(event.target)].sort().join('|');
        if (seenBombMutual.has(key)) return;
        seenBombMutual.add(key);
      }
      const meta = eventMeta(event);
      lines.push({ text: eventText(event, mode), pids: [event.attacker, event.target], icon: meta.icon, tone: meta.tone });
    });
    return lines;
  }

  let revealLineIndex = 0;

  function appendRevealLine(container, item, fallbackContext) {
    const line = node('div', 'reveal-line tone-' + (item.tone || 'block'));
    const delay = 0.4 + Math.min(revealLineIndex, 6) * 0.1;
    revealLineIndex += 1;
    line.style.setProperty('--delay', delay.toFixed(2) + 's');
    const icon = node('span', 'reveal-icon icon-' + (item.icon || 'gun'));
    icon.setAttribute('aria-hidden', 'true');
    const copy = node('div', 'reveal-copy');
    copy.append(node('p', '', item.text));
    (item.pids || []).forEach((pid) => fallbackContext.attachFallback(copy, pid));
    line.append(icon, copy);
    container.append(line);
    return line;
  }

  function killSummaryLines(events, game, actionMap) {
    const lines = [];
    const bothPairs = new Set();
    (Array.isArray(events) ? events : []).forEach((event) => {
      if (event && event.attack === 'GUN' && event.verdict === 'BOTH') {
        bothPairs.add([String(event.attacker), String(event.target)].sort().join('|'));
      }
    });
    const bombGroups = new Map();
    const bombOrder = [];
    (Array.isArray(events) ? events : []).forEach((event) => {
      if (!event) return;
      const attacker = revealName(event.attacker, game.mode);
      const target = revealName(event.target, game.mode);
      const pairKey = [String(event.attacker), String(event.target)].sort().join('|');
      if (event.attack === 'GUN') {
        if (event.verdict === 'KILL') {
          const pids = [event.attacker, event.target];
          lines.push({
            text: attacker + ' 开枪击杀 ' + target,
            pids,
            icon: 'gun',
            tone: lineTone(pids, true)
          });
        } else if (event.verdict === 'BOTH') {
          const actA = actionForPid(actionMap, event.attacker);
          const actT = actionForPid(actionMap, event.target);
          const pids = [event.attacker, event.target];
          lines.push({
            text: attacker + ' 与 ' + target + ' 同归于尽（' + attacker + ' ' + actLabel(actA && actA.act) + '、' +
              target + ' ' + actLabel(actT && actT.act) + '）',
            pids,
            icon: 'gun',
            tone: lineTone(pids, true)
          });
        }
      } else if (event.attack === 'BOMB' && event.verdict === 'KILL') {
        if (bothPairs.has(pairKey)) return;
        const key = String(event.attacker);
        if (!bombGroups.has(key)) {
          bombGroups.set(key, { pid: event.attacker, targets: [] });
          bombOrder.push(key);
        }
        const group = bombGroups.get(key);
        if (!group.targets.some((item) => samePid(item.pid, event.target))) {
          group.targets.push({ pid: event.target, name: target });
        }
      }
    });
    bombOrder.forEach((key) => {
      const group = bombGroups.get(key);
      const pids = [group.pid, ...group.targets.map((item) => item.pid)];
      lines.push({
        text: revealName(group.pid, game.mode) + ' 的炸弹炸死 ' + group.targets.map((item) => item.name).join('、'),
        pids,
        icon: 'bomb',
        tone: lineTone(pids, true)
      });
    });
    return lines;
  }

  function bombSummaryLines(events, game) {
    const groups = new Map();
    const order = [];
    (Array.isArray(events) ? events : []).forEach((event) => {
      if (!event || event.attack !== 'BOMB') return;
      const key = String(event.attacker);
      if (!groups.has(key)) {
        groups.set(key, { pid: event.attacker, killed: [], blocked: [], mutual: [] });
        order.push(key);
      }
      const group = groups.get(key);
      const target = revealName(event.target, game.mode);
      if (event.verdict === 'KILL') group.killed.push({ pid: event.target, name: target });
      else if (event.verdict === 'BLOCK') group.blocked.push({ pid: event.target, name: target });
      else if (event.verdict === 'DRAW') group.mutual.push({ pid: event.target, name: target });
    });
    return order.map((key) => {
      const group = groups.get(key);
      const parts = [];
      if (group.killed.length) parts.push('炸死 ' + group.killed.map((item) => item.name).join('、'));
      if (group.blocked.length) parts.push('被 ' + group.blocked.map((item) => item.name).join('、') + ' 的防炸弹挡住');
      if (group.mutual.length) parts.push('与 ' + group.mutual.map((item) => item.name).join('、') + ' 的炸弹互不伤害');
      const pids = [
        group.pid,
        ...group.killed.map((item) => item.pid),
        ...group.blocked.map((item) => item.pid),
        ...group.mutual.map((item) => item.pid)
      ];
      return {
        text: revealName(group.pid, game.mode) + ' 引爆炸弹：' + (parts.length ? parts.join('；') : '未造成伤害'),
        pids,
        icon: 'bomb',
        tone: lineTone(pids, group.killed.length > 0)
      };
    });
  }

  function roundResultStamp(reveal, game) {
    if (game.mode === 'DUEL') {
      if (reveal.double_death === true) return { text: '本轮同归于尽，本局重打', tone: 'clash' };
      const deaths = Array.isArray(reveal.deaths) ? reveal.deaths : [];
      const players = playersOf(game);
      const self = players.find((player) => samePid(player.pid, state.pid)) || null;
      const opponent = players.find((player) => self && !samePid(player.pid, self.pid)) || null;
      const selfDead = self && deaths.some((pid) => samePid(pid, self.pid));
      const opponentDead = opponent && deaths.some((pid) => samePid(pid, opponent.pid));
      if (selfDead && opponentDead) return { text: '本轮同归于尽，本局重打', tone: 'clash' };
      if (selfDead) return { text: '对手获胜', tone: 'lose' };
      if (opponentDead) return { text: '你获胜', tone: 'win' };
      return { text: '本轮无人死亡', tone: 'calm' };
    }
    const deaths = Array.isArray(reveal.deaths) ? reveal.deaths : [];
    return deaths.length
      ? { text: '本轮战罢', tone: 'calm' }
      : { text: '本轮无人死亡', tone: 'calm' };
  }

  function appendResultStamp(container, reveal, game) {
    const info = roundResultStamp(reveal, game);
    const stamp = node('div', 'reveal-result tone-' + info.tone);
    stamp.append(node('span', 'reveal-result-mark', info.text));
    container.append(stamp);
  }

  function selfFatalEvents(reveal) {
    const events = reveal && Array.isArray(reveal.events) ? reveal.events : [];
    return events.filter((event) => {
      if (!event) return false;
      if (event.verdict === 'KILL') return samePid(event.target, state.pid);
      if (event.verdict === 'BOTH') return samePid(event.attacker, state.pid) || samePid(event.target, state.pid);
      return false;
    });
  }

  function selfRevealAction(reveal) {
    const actions = reveal && Array.isArray(reveal.actions) ? reveal.actions : [];
    return actionForPid(actionsByPid(actions), state.pid);
  }

  function selfActionText(action) {
    if (!action) return '本轮没有你的有效动作记录';
    if (action.warning) return fallbackText(action, 'MULTI');
    const note = {
      RELOAD: '（没有防御）',
      GUN: '（没有防御）',
      BOMB: '（没有防御）',
      SHIELD: '（只挡开枪，挡不住炸弹）',
      SHIELD_BOMB: '（只挡炸弹，挡不住开枪）'
    }[action.act] || '';
    return '你的动作：' + actLabel(action.act) + note;
  }

  function selfDeathCauses(reveal) {
    const causes = [];
    const action = selfRevealAction(reveal);
    const selfText = selfActionText(action);
    selfFatalEvents(reveal).forEach((event) => {
      if (event.attack === 'GUN' && event.verdict === 'KILL') {
        causes.push({
          mark: '枪',
          className: 'is-gun',
          title: revealName(event.attacker, 'MULTI') + ' 开枪命中了你',
          detail: selfText
        });
        return;
      }
      if (event.attack === 'BOMB' && event.verdict === 'KILL') {
        causes.push({
          mark: '弹',
          className: 'is-bomb',
          title: revealName(event.attacker, 'MULTI') + ' 引爆炸弹，你被炸死',
          detail: '炸弹会波及除自己外所有存活玩家；' + selfText
        });
        return;
      }
      if (event.attack === 'GUN' && event.verdict === 'BOTH') {
        const selfAttacker = samePid(event.attacker, state.pid);
        const otherPid = selfAttacker ? event.target : event.attacker;
        const otherName = revealName(otherPid, 'MULTI');
        causes.push({
          mark: '并',
          className: 'is-both',
          title: '与 ' + otherName + ' 同归于尽',
          detail: selfAttacker
            ? '你开枪，' + otherName + ' 引爆炸弹，双方同归于尽'
            : otherName + ' 开枪，你引爆炸弹，双方同归于尽'
        });
      }
    });
    if (!causes.length) {
      causes.push({
        mark: '亡',
        className: 'is-generic',
        title: '你已阵亡',
        detail: selfText
      });
    }
    return causes;
  }

  function selfDiedInReveal(reveal) {
    if (!reveal) return false;
    const deaths = Array.isArray(reveal.deaths) ? reveal.deaths : [];
    if (deaths.some((pid) => samePid(pid, state.pid))) return true;
    return selfFatalEvents(reveal).length > 0;
  }

  function isMobileViewport() {
    return Boolean(window.matchMedia && window.matchMedia('(max-width: 780px)').matches);
  }

  function scrollToRevealOnMobile() {
    if (!isMobileViewport()) return;
    const panel = document.querySelector('.reveal-panel');
    if (!panel) return;
    requestAnimationFrame(() => {
      const top = panel.getBoundingClientRect().top + window.scrollY - 12;
      const reduceMotion = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
      window.scrollTo({ top: Math.max(0, top), behavior: reduceMotion ? 'auto' : 'smooth' });
    });
  }

  function scrollGameTopOnMobile() {
    if (!isMobileViewport()) return;
    const view = $('view-game');
    if (!view) return;
    requestAnimationFrame(() => {
      const top = view.getBoundingClientRect().top + window.scrollY - 12;
      window.scrollTo({ top: Math.max(0, top), behavior: 'auto' });
    });
  }

  function showDeathDialog(reveal, game, matchOver) {
    const list = $('death-cause-list');
    if (!list) return;
    list.replaceChildren();
    selfDeathCauses(reveal).forEach((cause) => {
      const card = node('div', 'death-cause ' + cause.className);
      card.append(node('span', 'death-cause-mark', cause.mark));
      const copy = node('div', 'death-cause-copy');
      copy.append(node('strong', 'death-cause-title', cause.title));
      copy.append(node('span', 'death-cause-detail', cause.detail));
      card.append(copy);
      list.append(card);
    });
    const roundNo = reveal && reveal.round_no !== undefined && reveal.round_no !== null
      ? String(reveal.round_no)
      : (game && game.roundNo !== null && game.roundNo !== undefined ? String(game.roundNo) : '—');
    text('death-round', '第 ' + roundNo + ' 轮 · ' +
      (matchOver ? '对局已分胜负，查看结果' : '你已出局，可继续观战'));
    text('death-dismiss', matchOver ? '查看战果' : '继续观战');
    if (!$('death-dialog').open) $('death-dialog').showModal();
  }

  function selfRoundSoundCues(reveal) {
    const game = state.game;
    if (!game || !reveal) return [];
    const self = selfPlayer();
    const selfPid = self ? self.pid : state.pid;
    if (selfPid === null || selfPid === undefined) return [];
    const cues = [];
    const add = (name, at) => {
      const existing = cues.find((cue) => cue.name === name);
      if (existing) {
        existing.at = Math.min(existing.at, at);
        return;
      }
      cues.push({ name, at });
    };
    const actions = Array.isArray(reveal.actions) ? reveal.actions : [];
    const events = Array.isArray(reveal.events) ? reveal.events : [];
    const actionMap = actionsByPid(actions);
    const selfAction = actionForPid(actionMap, selfPid);
    const selfAct = selfAction && selfAction.act;
    const againstSelf = events.filter((event) => event && samePid(event.target, selfPid));
    const bySelf = events.filter((event) => event && samePid(event.attacker, selfPid));
    const blockedGun = againstSelf.some((event) => event.attack === 'GUN' && event.verdict === 'BLOCK');
    const blockedBomb = againstSelf.some((event) => event.attack === 'BOMB' && event.verdict === 'BLOCK');
    const selfDied = events.some((event) => {
      if (!event) return false;
      if (event.verdict === 'KILL') return samePid(event.target, selfPid);
      if (event.verdict === 'BOTH') return samePid(event.attacker, selfPid) || samePid(event.target, selfPid);
      return false;
    });
    const bombInvolved = againstSelf.some((event) => event.attack === 'BOMB' && event.verdict !== 'BLOCK') ||
      bySelf.some((event) => event.attack === 'BOMB');

    if (selfAct === 'RELOAD') add('reload', 0.01);
    else if (selfAct === 'GUN') add('gun', 0.01);
    else if (selfAct === 'BOMB') add('bomb', 0.04);
    else if (selfAct === 'SHIELD') add(blockedGun ? 'blockGun' : 'emptyShield', blockedGun ? 0.1 : 0.06);
    else if (selfAct === 'SHIELD_BOMB') add(blockedBomb ? 'blockBomb' : 'emptyShield', blockedBomb ? 0.1 : 0.06);
    if (blockedGun) add('blockGun', 0.1);
    if (blockedBomb) add('blockBomb', 0.1);
    if (bySelf.some((event) => event.attack === 'GUN')) add('gun', 0.01);
    if (bombInvolved) add('bomb', 0.04);
    if (selfDied) add('death', 0.1);
    return cues;
  }

  function renderReveal() {
    const game = state.game;
    const reveal = game.reveal;
    const actions = $('round-actions');
    if (!actions) return;
    actions.replaceChildren();
    actions.className = 'round-actions';
    revealLineIndex = 0;
    const deaths = $('round-deaths');
    if (deaths) {
      deaths.replaceChildren();
      deaths.hidden = true;
    }
    const doubleDeath = $('double-death-warning');
    if (doubleDeath) doubleDeath.hidden = true;
    const stageMessage = $('round-stage-message');
    if (stageMessage) {
      stageMessage.textContent = '';
      stageMessage.hidden = true;
    }

    if (!reveal) {
      text('reveal-round', '');
      actions.append(node('p', 'empty-copy reveal-empty', '出招阶段 · 结算后在此回放本轮回合'));
      return;
    }

    const setPrefix = game.mode === 'DUEL' && game.setNo !== null ? '第 ' + String(game.setNo) + ' 局 · ' : '';
    const setSuffix = reveal.set_over === true && reveal.match_over !== true ? '（本局结束）' : '';
    text('reveal-round', setPrefix + '第 ' + String(reveal.round_no) + ' 轮' + setSuffix);
    actions.classList.add('is-reveal');

    const actionList = Array.isArray(reveal.actions) ? reveal.actions : [];
    const eventList = Array.isArray(reveal.events) ? reveal.events : null;
    const actionMap = actionsByPid(actionList);
    const fallbackContext = makeFallbackContext(game, actionMap);

    if (!eventList) {
      // 兼容未下发 events[] 的旧服务端：退回动作清单展示。
      if (!actionList.length) actions.append(node('p', 'empty-copy', '本轮暂未揭示动作。'));
      actionList.forEach((action) => actions.append(buildActionRow(action, game, fallbackContext)));
      appendResultStamp(actions, reveal, game);
      return;
    }

    if (game.mode === 'DUEL') {
      const actionSection = node('section', 'reveal-section');
      actionSection.append(node('p', 'reveal-section-title', '本轮行动'));
      if (!actionList.length) actionSection.append(node('p', 'empty-copy', '本轮暂未揭示动作。'));
      actionList.forEach((action) => actionSection.append(buildActionRow(action, game, fallbackContext)));
      actions.append(actionSection);

      const eventSection = node('section', 'reveal-section');
      eventSection.append(node('p', 'reveal-section-title', '本轮经过'));
      const eventLines = displayedEventLines(eventList, game.mode);
      if (!eventLines.length) eventSection.append(node('p', 'empty-copy', '本轮没有发生攻击。'));
      eventLines.forEach((item) => appendRevealLine(eventSection, item, fallbackContext));
      actions.append(eventSection);
      appendResultStamp(actions, reveal, game);
      return;
    }

    const selfAction = actionForPid(actionMap, state.pid);
    const selfSection = node('section', 'reveal-section');
    selfSection.append(node('p', 'reveal-section-title', '你的动作'));
    if (selfAction) selfSection.append(buildActionRow(selfAction, game, fallbackContext));
    else selfSection.append(node('p', 'empty-copy', '本轮没有你的有效动作记录。'));
    actions.append(selfSection);

    const relevantLines = displayedEventLines(eventList.filter((event) => event &&
      (samePid(event.attacker, state.pid) || samePid(event.target, state.pid))), game.mode);
    if (relevantLines.length) {
      const section = node('section', 'reveal-section');
      section.append(node('p', 'reveal-section-title', '与你相关'));
      relevantLines.forEach((item) => appendRevealLine(section, item, fallbackContext));
      actions.append(section);
    }

    const killLines = killSummaryLines(eventList, game, actionMap);
    if (killLines.length) {
      const killSection = node('section', 'reveal-section');
      killSection.append(node('p', 'reveal-section-title', '击杀摘要'));
      killLines.forEach((item) => appendRevealLine(killSection, item, fallbackContext));
      actions.append(killSection);
    }

    const bombLines = bombSummaryLines(eventList, game);
    if (bombLines.length) {
      const section = node('section', 'reveal-section');
      section.append(node('p', 'reveal-section-title', '炸弹全图结果'));
      bombLines.forEach((item) => appendRevealLine(section, item, fallbackContext));
      actions.append(section);
    }

    const details = node('details', 'reveal-all-actions');
    details.open = Boolean(game.showAllActions);
    details.addEventListener('toggle', () => {
      if (state.game === game) game.showAllActions = details.open;
    });
    details.append(node('summary', '', '查看本轮全部动作与目标'));
    const allList = node('div', 'reveal-all-list');
    actionList.forEach((action) => allList.append(buildActionRow(action, game, fallbackContext)));
    const allEventLines = displayedEventLines(eventList, game.mode);
    if (allEventLines.length) {
      const eventWrap = node('div', 'reveal-all-events');
      eventWrap.append(node('p', 'reveal-section-title', '全部攻击判定'));
      allEventLines.forEach((item) => appendRevealLine(eventWrap, item, fallbackContext));
      allList.append(eventWrap);
    }
    details.append(allList);
    actions.append(details);
    appendResultStamp(actions, reveal, game);
  }

  function renderActionStatus() {
    const game = state.game;
    if (!game) return;
    const self = selfPlayer();
    const spectating = Boolean(game.mode === 'MULTI' && self && self.alive === false);
    $('spectator-panel').hidden = !spectating;
    $('exit-spectate').disabled = game.spectateExitPending || !connection.isOpen;
    text('exit-spectate', game.spectateExitPending ? '正在退出…' : '退出观战');
    const warning = $('action-warning');
    if (warning) {
      warning.hidden = true;
      warning.textContent = '';
    }
    const status = $('action-status');
    if (status) {
      status.hidden = true;
      status.textContent = '';
    }
    const stageMessage = $('round-stage-message');
    if (stageMessage) stageMessage.hidden = true;
  }

  function hideScorePips() {
    const pips = $('game-score-pips');
    if (!pips) return;
    pips.hidden = true;
    pips.replaceChildren();
  }

  function renderScorePips(selfScore, oppScore) {
    const pips = $('game-score-pips');
    if (!pips) return;
    pips.replaceChildren();
    pips.hidden = false;
    const side = (className, wins) => {
      const wrap = node('span', 'score-pip-side ' + className);
      for (let index = 0; index < 2; index += 1) {
        wrap.append(node('span', 'score-pip' + (index < wins ? ' is-filled' : '')));
      }
      return wrap;
    };
    pips.append(side('is-self', selfScore), node('span', 'score-pip-sep', '—'), side('is-opponent', oppScore));
  }

  function pulseScore() {
    const element = $('game-score');
    if (!element) return;
    element.classList.remove('is-set-pulse');
    void element.offsetWidth;
    element.classList.add('is-set-pulse');
    if (state.scorePulseTimer) clearTimeout(state.scorePulseTimer);
    state.scorePulseTimer = setTimeout(() => element.classList.remove('is-set-pulse'), 1600);
  }

  const SET_BREAK_MS = 3000;

  function isSetBreakReveal(game) {
    const reveal = game ? game.reveal : null;
    return Boolean(game && game.mode === 'DUEL' && reveal &&
      reveal.set_over === true && reveal.match_over !== true);
  }

  function stopSetBreakCountdown() {
    if (state.setBreakTimer) {
      clearInterval(state.setBreakTimer);
      state.setBreakTimer = null;
    }
  }

  function updateSetBreakCountdown() {
    const game = state.game;
    if (!game) return;
    const remaining = Math.max(0, Number(game.setBreakDeadline || 0) - Date.now());
    const reveal = game.reveal;
    const setNo = reveal && reveal.set_no !== undefined && reveal.set_no !== null
      ? Number(reveal.set_no) : Number(game.setNo || 1);
    const prefix = $('set-break-next-prefix');
    const count = $('set-break-countdown');
    const suffix = $('set-break-next-suffix');
    if (prefix && count && suffix) {
      if (remaining > 0) {
        prefix.textContent = '第 ' + String(setNo + 1) + ' 局将在';
        count.hidden = false;
        count.textContent = String(Math.ceil(remaining / 1000));
        suffix.hidden = false;
        suffix.textContent = '秒后开始';
      } else {
        prefix.textContent = '第 ' + String(setNo + 1) + ' 局即将开始…';
        count.hidden = true;
        count.textContent = '';
        suffix.hidden = true;
        suffix.textContent = '';
      }
    }
    const bar = $('set-break-bar');
    if (bar) bar.style.width = String(Math.max(0, Math.min(100, (remaining / SET_BREAK_MS) * 100))) + '%';
  }

  function startSetBreakCountdown() {
    stopSetBreakCountdown();
    updateSetBreakCountdown();
    state.setBreakTimer = setInterval(updateSetBreakCountdown, 100);
  }

  function renderSetBreak(game) {
    const card = $('set-break');
    if (!card) return;
    const show = isSetBreakReveal(game);
    card.hidden = !show;
    if (!show) return;
    const reveal = game.reveal;
    const players = playersOf(game);
    const self = selfPlayer() || players[0] || null;
    const opponent = players.find((player) => self && !samePid(player.pid, self.pid)) || null;
    const scoreOf = (player) => (player && game.scores && game.scores[player.pid] !== undefined
      ? Number(game.scores[player.pid]) : 0);
    const selfScore = scoreOf(self);
    const oppScore = scoreOf(opponent);
    const setNo = reveal.set_no !== undefined && reveal.set_no !== null
      ? Number(reveal.set_no) : Number(game.setNo || 1);
    text('set-break-title', '第 ' + String(setNo) + ' 局结束');
    text('set-break-self', (self ? String(self.name || '你') : '你') + '（你）');
    text('set-break-score', String(selfScore) + ' : ' + String(oppScore));
    text('set-break-opponent', opponent ? String(opponent.name || '对手') : '对手');
    updateSetBreakCountdown();
  }

  function renderGame() {
    const game = state.game;
    if (!game) return;
    const players = playersOf(game);
    text('game-mode', modeLabel(game.mode));
    text('game-training', '人机练习 · 计入双人胜场榜');
    $('game-training').hidden = !(game.mode === 'DUEL' && players.some((player) => player.is_bot));

    if (game.roundNo === null || game.roundNo === undefined) {
      text('game-round', game.roomCode ? '房间 ' + game.roomCode + ' · 等待第一轮' : '等待第一轮');
    } else {
      text('game-round', (game.setNo !== null ? '第 ' + game.setNo + ' 局 · ' : '') + '第 ' + game.roundNo + ' 轮');
    }

    if (game.mode === 'DUEL') {
      if (game.scores && typeof game.scores === 'object') {
        const self = selfPlayer() || players[0] || null;
        const opponent = players.find((player) => self && !samePid(player.pid, self.pid)) || null;
        const scoreOf = (player) => (player && game.scores[player.pid] !== undefined
          ? Number(game.scores[player.pid]) : 0);
        const selfScore = scoreOf(self);
        const oppScore = scoreOf(opponent);
        text('game-score', '你 ' + String(selfScore) + ' : ' + String(oppScore) + ' 对手');
        renderScorePips(selfScore, oppScore);
      } else {
        text('game-score', '三局两胜 · 等待比分');
        hideScorePips();
      }
    } else {
      const aliveCount = players.filter((player) => player.alive === true).length;
      text('game-score', '存活 ' + aliveCount + ' / ' + players.length);
      hideScorePips();
    }

    renderPlayers();
    renderOfflineNotices();
    renderReveal();
    renderSetBreak(game);
    renderActionStatus();
    renderActionButtons();
  }

  function openTargetDialog() {
    if (!canSubmitAction() || state.game.mode !== 'MULTI') return;
    state.game.selectedAct = 'GUN';
    state.game.selectedTarget = null;
    message('target-message', '', false);
    renderTargets();
    if (!$('target-dialog').open) $('target-dialog').showModal();
  }

  function renderTargets() {
    const game = state.game;
    if (!game) return;
    const list = $('target-list');
    list.replaceChildren();
    const opponents = playersOf(game).filter((player) => !samePid(player.pid, state.pid));
    opponents.forEach((player) => {
      const selectable = player.alive === true && player.left !== true;
      const button = node('button', 'target-option' + (samePid(player.pid, game.selectedTarget) ? ' is-selected' : ''));
      button.type = 'button';
      button.disabled = !selectable;
      const copy = node('span');
      copy.append(node('strong', '', player.name || '未命名牛仔'));
      const flags = [selectable ? '存活' : (player.left ? '已退出观战' : '已出局')];
      if (player.is_bot) flags.push('人机');
      if (player.offline) flags.push('离线');
      copy.append(node('small', '', flags.join(' · ')));
      button.append(copy, node('span', 'target-ammo', '弹药 ' + String(player.ammo ?? '—')));
      button.addEventListener('click', () => {
        if (!canSubmitAction()) return;
        game.selectedTarget = player.pid;
        message('target-message', '', false);
        renderTargets();
        renderActionHint();
      });
      list.append(button);
    });
    if (!opponents.length) list.append(node('p', 'empty-copy', '暂无其他牛仔。'));
    $('target-confirm').disabled = game.selectedTarget === null || !canSubmitAction();
  }

  function submitAction(act, target, isAuto) {
    if (!canSubmitAction()) return;
    const game = state.game;
    if (game.mode === 'MULTI' && act === 'GUN' && (target === null || target === undefined)) {
      if (!isAuto) message('target-message', '请先选择存活目标。', true);
      return;
    }
    const fields = { act };
    if (game.mode === 'MULTI' && act === 'GUN') fields.target = target;
    if (!connection.send('ACTION', fields)) {
      game.submitError = '动作发送失败，请检查连接';
      renderGame();
      return;
    }

    game.locked = true;
    game.phase = 'submitted';
    game.submittedThisRound = true;
    game.autoSubmitArmed = false;
    game.selectedAct = null;
    game.selectedTarget = null;
    game.requestedAct = act;
    game.effectiveAct = null;
    game.warning = '';
    game.submitError = '';
    closeDialog($('target-dialog'));
    renderGame();
  }

  function actionWarning(payload) {
    if (!payload.warning) return '';
    if (payload.warning === 'LOW_AMMO_RELOAD') return '弹药不足，已改为装弹';
    if (payload.warning === 'INVALID_TARGET_SHIELD') return '目标无效，已改为防御';
    return '动作有调整，已自动生效';
  }

  function renderResult() {
    const result = state.result;
    if (!result) return;
    const ranking = Array.isArray(result.kill_ranking) ? result.kill_ranking : [];
    const noWinner = result.winner === null || result.winner === undefined;
    text('result-title', result.mode === 'MULTI' ? '本场战绩' : '决斗落幕');
    const winnerBox = $('result-winner');
    winnerBox.replaceChildren();
    if (noWinner) {
      winnerBox.textContent = '无人获胜';
    } else {
      const winnerName = playerName(result.winner, ranking);
      const isSelf = samePid(result.winner, state.pid);
      let verdict;
      if (result.mode === 'DUEL') verdict = isSelf ? '你获胜' : '对手获胜';
      else verdict = isSelf ? '你获胜' : winnerName + ' 获胜';
      winnerBox.append(node('span', 'result-verdict', verdict));
      if (result.mode === 'DUEL' || isSelf) {
        winnerBox.append(node('small', 'result-winner-name', '胜者：' + winnerName));
      }
    }
    text('result-reason', REASON_LABELS[result.reason] || '本场结束');

    const scoreWrap = $('result-scores');
    scoreWrap.replaceChildren();
    if (result.scores && typeof result.scores === 'object') {
      Object.entries(result.scores).forEach(([pid, score]) => {
        const card = node('div', 'score-card');
        card.append(node('span', '', playerName(pid, ranking)), node('strong', '', score), node('small', '', '局胜场'));
        scoreWrap.append(card);
      });
    }
    scoreWrap.hidden = scoreWrap.childElementCount === 0;

    $('kill-ranking-wrap').hidden = result.mode !== 'MULTI';
    const tbody = $('kill-ranking');
    tbody.replaceChildren();
    if (result.mode === 'MULTI') {
      ranking.forEach((entry) => {
        const row = node('tr', samePid(entry.pid, state.pid) ? 'is-self' : '');
        row.append(node('td', 'rank-number', entry.rank));
        const nameCell = node('td', '', entry.name || '未命名牛仔');
        if (samePid(entry.pid, state.pid)) nameCell.textContent += '（你）';
        row.append(nameCell, node('td', '', entry.kills));
        const flags = [entry.alive === true ? '存活' : '出局'];
        if (entry.offline) flags.push('离线');
        if (entry.left) flags.push('已退出观战');
        if (entry.is_bot) flags.push('人机');
        row.append(node('td', '', flags.join(' · ')));
        tbody.append(row);
      });
      if (!ranking.length) {
        const row = node('tr');
        const cell = node('td', '', '暂未提供击杀榜数据。');
        cell.colSpan = 4;
        row.append(cell);
        tbody.append(row);
      }
    }
    $('back-to-lobby').disabled = state.resultPending || !connection.isOpen;
    text('back-to-lobby', state.resultPending ? '正在返回…' : '返回大厅');
  }

  function requestLeaderboard() {
    const board = state.leaderboard;
    board.loading = true;
    board.message = '';
    board.entries = [];
    renderLeaderboard();
    if (!connection.send('GET_LEADERBOARD', { mode: board.mode, period: board.period })) {
      board.loading = false;
      board.message = '连接不可用，无法读取榜单';
      renderLeaderboard();
    }
  }

  function renderLeaderboard() {
    const board = state.leaderboard;
    document.querySelectorAll('.leaderboard-mode').forEach((button) => button.classList.toggle('is-active', button.dataset.mode === board.mode));
    document.querySelectorAll('.leaderboard-period').forEach((button) => button.classList.toggle('is-active', button.dataset.period === board.period));
    text('leaderboard-caption', (board.mode === 'DUEL' ? '双人' : '多人') + ' · ' + (board.period === 'DAILY' ? '日榜' : '总榜'));
    text('leaderboard-date', board.period === 'DAILY' ? board.date || '' : '');
    message('leaderboard-message', board.loading ? '正在读取…' : board.message || (!board.entries.length ? '暂无上榜记录' : ''), false);
    const tbody = $('leaderboard-entries');
    tbody.replaceChildren();
    board.entries.forEach((entry) => {
      const row = node('tr');
      row.append(node('td', 'rank-number', entry.rank), node('td', '', entry.name || '未命名牛仔'), node('td', '', entry.wins));
      tbody.append(row);
    });
  }

  function currentViewMessageId() {
    const ids = {
      lobby: 'lobby-message',
      duelMatch: 'duel-match-message',
      room: 'room-message',
      result: 'result-message',
      leaderboard: 'leaderboard-message'
    };
    return ids[state.view] || null;
  }

  /* 认证 */
  connection.on('REGISTER_ACK', (payload) => {
    state.authPending = false;
    setConnectionStatus(connection.isOpen ? 'online' : 'offline', connection.isOpen ? '已连接' : '未连接');
    if (!payload.ok) return message('register-message', serverMessage(payload, '注册失败'), true);
    const username = $('register-username').value;
    $('register-form').reset();
    $('login-username').value = username;
    switchAuth('login', '注册成功，请使用账号密码登录。');
  });

  connection.on('LOGIN_ACK', (payload) => {
    state.authPending = false;
    setConnectionStatus(connection.isOpen ? 'online' : 'offline', connection.isOpen ? '已连接' : '未连接');
    if (!payload.ok) return message('login-message', serverMessage(payload, '登录失败'), true);
    state.pid = payload.pid;
    state.name = payload.name || '';
    $('login-form').reset();
    $('register-form').reset();
    enterLobby('');
  });

  connection.on('RENAME_ACK', (payload) => {
    if (!payload.ok) return message('lobby-message', serverMessage(payload, '改名失败'), true);
    state.name = payload.name || '';
    renderLobby();
    message('lobby-message', '昵称已更新。', false);
  });

  /* 匹配与房间 */
  connection.on('MATCH_STATUS', (payload) => {
    if (payload.mode !== 'DUEL') return;
    if (!state.match || state.match.mode !== payload.mode) {
      state.match = { mode: 'DUEL', waitingCount: null, deadlineMs: Date.now() + 30000,
        clockOffset: 0, cancelPending: false, botPending: false };
      showView('duelMatch');
    }
    const serverTime = Number(payload.server_time_ms);
    if (Number.isFinite(serverTime)) state.match.clockOffset = serverTime - Date.now();
    state.match.waitingCount = payload.waiting_count === undefined ? null : payload.waiting_count;
    if (Number.isFinite(Number(payload.deadline_ms))) state.match.deadlineMs = Number(payload.deadline_ms);
    state.match.status = '正在寻找对手…';
    message('duel-match-message', '', false);
    renderMatch();
  });

  connection.on('MATCH_CANCEL_ACK', (payload) => {
    if (!payload.ok) {
      if (state.match) state.match.cancelPending = false;
      message('duel-match-message', '取消匹配失败，请稍后再试。', true);
      renderMatch();
      return;
    }
    enterLobby('已取消匹配。');
  });

  connection.on('CREATE_ROOM_ACK', (payload) => {
    if (!payload.ok) return message('lobby-message', serverMessage(payload, '创建房间失败'), true);
    if (payload.practice) return message('lobby-message', '正在准备练习局，马上开始…', false);
    if (payload.room) acceptRoom(payload.room);
    else message('lobby-message', '房间已创建，正在进入…', false);
  });

  connection.on('ROOM_PREVIEW', (payload) => {
    if (!payload.ok) return message('lobby-message', serverMessage(payload, '房间不存在或不可加入'), true);
    openRoomPreview(payload);
  });

  connection.on('JOIN_ACK', (payload) => {
    if (!payload.ok) {
      $('preview-join').disabled = false;
      return message('preview-message', serverMessage(payload, '加入房间失败'), true);
    }
    closeDialog($('room-preview-dialog'));
    if (payload.room) acceptRoom(payload.room);
  });

  connection.on('ROOM_INFO', (payload) => {
    if (payload.room) acceptRoom(payload.room);
  });

  connection.on('ROOM_BOT_ACK', (payload) => {
    if (!payload.ok) return message('room-message', serverMessage(payload, '人机操作失败'), true);
    message('room-message', '人机已更新。', false);
  });

  connection.on('LEAVE_ROOM_ACK', (payload) => {
    if (!payload.ok) return message('room-message', '退出房间失败，请稍后再试。', true);
    enterLobby('已退出房间。');
  });

  /* 对局与回合 */
  connection.on('GAME_START', (payload) => {
    closeGameDialogs();
    stopSetBreakCountdown();
    state.match = null;
    state.result = null;
    state.resultPending = false;
    state.game = newGame(payload);
    showRoundBanner('');
    showView('game');
    message('spectate-message', '', false);
    renderGame();
  });

  connection.on('ROUND_START', (payload) => {
    closeDialog($('target-dialog'));
    stopSetBreakCountdown();
    const game = ensureGame(payload.mode);
    game.setBreakDeadline = 0;
    const previousSetNo = game.setNo;
    game.mode = payload.mode;
    game.players = Array.isArray(payload.players) ? payload.players : [];
    game.scores = payload.scores && typeof payload.scores === 'object' ? payload.scores : null;
    game.roundNo = payload.round_no;
    game.setNo = payload.set_no === undefined ? null : payload.set_no;
    game.deadlineMs = Number.isFinite(Number(payload.deadline_ms)) ? Number(payload.deadline_ms) : null;
    game.clockOffset = Number.isFinite(Number(payload.server_time_ms)) ? Number(payload.server_time_ms) - Date.now() : 0;
    game.requestedAct = null;
    game.effectiveAct = null;
    game.warning = '';
    game.submitError = '';
    game.reveal = null;
    game.showAllActions = false;
    game.selectedAct = null;
    game.selectedTarget = null;
    game.submittedThisRound = false;
    game.autoSubmitArmed = false;
    game.spectateExitPending = false;
    const self = selfPlayer();
    const alive = Boolean(self && self.alive === true);
    game.locked = !alive;
    game.phase = alive ? 'choosing' : 'spectate';
    message('spectate-message', '', false);
    showView('game');
    renderGame();
    scrollGameTopOnMobile();
    const nextSetNo = payload.set_no === undefined || payload.set_no === null ? null : Number(payload.set_no);
    const previous = previousSetNo === null || previousSetNo === undefined ? null : Number(previousSetNo);
    if (nextSetNo !== null && (previous === null || previous !== nextSetNo)) {
      showRoundBanner('第 ' + nextSetNo + ' 局开始 · 弹药已清空');
      pulseScore();
    } else {
      showRoundBanner('第 ' + String(payload.round_no) + ' 轮 · ' + (alive ? '请选择行动' : '观战中'));
    }
  });

  connection.on('ACTION_ACK', (payload) => {
    const game = state.game;
    if (!game) return;
    if (payload.warning) game.warning = actionWarning(payload);
    if (payload.ok) {
      game.locked = true;
      if (game.phase !== 'result') game.phase = 'submitted';
      if (payload.requested_act) game.requestedAct = payload.requested_act;
      game.effectiveAct = payload.effective_act || game.requestedAct;
      game.submitError = '';
    } else if (game.phase !== 'result') {
      game.locked = true;
      game.phase = 'submitted';
      game.submittedThisRound = true;
      game.autoSubmitArmed = false;
      game.submitError = serverMessage(payload, '动作未被接受，等待本轮结算');
    }
    renderGame();
  });

  connection.on('ROUND_RESULT', (payload) => {
    closeDialog($('target-dialog'));
    const game = ensureGame(payload.mode);
    game.mode = payload.mode;
    game.players = Array.isArray(payload.players) ? payload.players : game.players;
    game.scores = payload.scores && typeof payload.scores === 'object' ? payload.scores : game.scores;
    game.roundNo = payload.round_no;
    game.setNo = payload.set_no === undefined ? game.setNo : payload.set_no;
    game.phase = 'result';
    game.locked = true;
    game.warning = '';
    game.submitError = '';
    game.selectedAct = null;
    game.selectedTarget = null;
    game.reveal = payload;
    game.showAllActions = false;
    if (isSetBreakReveal(game)) {
      game.setBreakDeadline = Date.now() + SET_BREAK_MS;
      startSetBreakCountdown();
      showRoundBanner('');
    } else {
      game.setBreakDeadline = 0;
      stopSetBreakCountdown();
    }
    renderGame();
    if (window.CowboyAudio) window.CowboyAudio.playRound(selfRoundSoundCues(payload));
    if (game.mode === 'MULTI' && !game.deathModalShown && selfDiedInReveal(payload)) {
      game.deathModalShown = true;
      showDeathDialog(payload, game, payload.match_over === true);
    }
    if (payload.match_over !== true) scrollToRevealOnMobile();
  });

  connection.on('PLAYER_OFFLINE', (payload) => {
    if (state.game) {
      const player = playersOf(state.game).find((item) => samePid(item.pid, payload.pid));
      if (player) player.offline = true;
      const name = payload.name || (player && player.name) || '牛仔';
      state.game.warning = String(name) + ' 离线，人机接管';
      renderGame();
      if ($('target-dialog').open) renderTargets();
    } else if (state.room) {
      const players = Array.isArray(state.room.players) ? state.room.players : [];
      const player = players.find((item) => samePid(item.pid, payload.pid));
      if (player) player.offline = true;
      message('room-message', String(payload.name || '牛仔') + ' 离线，人机接管', false);
      renderRoom();
    }
  });

  connection.on('EXIT_SPECTATE_ACK', (payload) => {
    if (!payload.ok) {
      if (state.game) state.game.spectateExitPending = false;
      message('spectate-message', '退出观战失败，请稍后再试。', true);
      renderActionStatus();
      return;
    }
    enterLobby('已退出观战，回到大厅。');
  });

  connection.on('GAME_OVER', (payload) => {
    closeDialog($('target-dialog'));
    stopSetBreakCountdown();
    state.result = payload;
    state.resultPending = false;
    showRoundBanner('');
    showView('result');
    message('result-message', '', false);
    renderResult();
  });

  connection.on('BACK_TO_LOBBY_ACK', (payload) => {
    state.resultPending = false;
    if (!payload.ok) {
      message('result-message', '返回大厅失败，请重试。', true);
      renderResult();
      return;
    }
    enterLobby('已返回大厅，本场房间已清理。');
  });

  /* 四榜与通用错误 */
  connection.on('LEADERBOARD', (payload) => {
    const board = state.leaderboard;
    if (payload.mode !== board.mode || payload.period !== board.period) return;
    board.loading = false;
    board.entries = payload.ok && Array.isArray(payload.entries) ? payload.entries : [];
    board.date = payload.date || '';
    board.message = payload.ok ? '' : serverMessage(payload, '榜单读取失败');
    renderLeaderboard();
  });

  connection.on('ERROR', (payload) => {
    const value = serverMessage(payload, '操作未成功');
    if (state.game && state.view === 'game') {
      state.game.submitError = value;
    } else {
      const id = currentViewMessageId();
      if (id) message(id, value, true);
      else if (state.view === 'auth') {
        message(state.authMode === 'register' ? 'register-message' : 'login-message', value, true);
      } else notify(value, true);
    }
    if (state.match) {
      state.match.cancelPending = false;
      renderMatch();
    }
    if (state.game) {
      state.game.spectateExitPending = false;
      renderActionStatus();
      if (state.view === 'game') renderGame();
    }
  });

  connection.onOpen(() => {
    setConnectionStatus('online', '已连接');
    if (state.game) renderGame();
  });

  connection.onError(() => {
    if (!connection.isOpen) return;
    if (state.game && state.view === 'game') {
      state.game.submitError = '连接异常，请检查网络';
      renderGame();
    } else {
      notify('连接异常，请检查网络', true);
    }
  });

  connection.onClose(() => {
    setConnectionStatus('offline', '连接已断开');
    resetAfterDisconnect();
  });

  /* 表单与按钮 */
  $('tab-login').addEventListener('click', () => switchAuth('login'));
  $('tab-register').addEventListener('click', () => switchAuth('register'));

  $('login-form').addEventListener('submit', (event) => {
    event.preventDefault();
    if (!connection.isOpen || state.authPending) return message('login-message', '尚未连接，请稍候再试。', true);
    const username = $('login-username').value.trim();
    const password = $('login-password').value;
    state.authPending = true;
    setConnectionStatus('online', '已连接');
    message('login-message', '正在登录…', false);
    if (!connection.send('LOGIN', { username, password })) {
      state.authPending = false;
      setConnectionStatus('offline', '连接不可用');
      message('login-message', '登录请求发送失败。', true);
    }
  });

  $('register-form').addEventListener('submit', (event) => {
    event.preventDefault();
    if (!connection.isOpen || state.authPending) return message('register-message', '尚未连接，请稍候再试。', true);
    const username = $('register-username').value.trim();
    const password = $('register-password').value;
    const name = $('register-name').value.trim();
    const fields = { username, password };
    if (name) fields.name = name;
    state.authPending = true;
    setConnectionStatus('online', '已连接');
    message('register-message', '正在注册…', false);
    if (!connection.send('REGISTER', fields)) {
      state.authPending = false;
      setConnectionStatus('offline', '连接不可用');
      message('register-message', '注册请求发送失败。', true);
    }
  });

  $('rename-form').addEventListener('submit', (event) => {
    event.preventDefault();
    const name = $('rename-name').value.trim();
    if (!name) return message('lobby-message', '昵称不能为空。', true);
    if (connection.send('RENAME', { name })) message('lobby-message', '正在改名…', false);
  });
  const renameToggle = $('toggle-rename');
  if (renameToggle) {
    renameToggle.addEventListener('click', () => {
      const panel = $('rename-panel');
      if (!panel) return;
      panel.hidden = !panel.hidden;
      renameToggle.setAttribute('aria-expanded', String(!panel.hidden));
      renameToggle.textContent = panel.hidden ? '更换展示昵称' : '收起改名';
      if (!panel.hidden) $('rename-name').focus();
    });
  }

  $('match-duel').addEventListener('click', () => startMatch('DUEL', false));
  $('match-duel-bot').addEventListener('click', () => startMatch('DUEL', true));
  $('duel-bot-now').addEventListener('click', () => startMatch('DUEL', true));
  $('create-duel').addEventListener('click', () => connection.send('CREATE_ROOM', { mode: 'DUEL' }));
  $('create-multi').addEventListener('click', () => {
    if (connection.send('CREATE_ROOM', { mode: 'MULTI' })) message('lobby-message', '正在创建多人房间…', false);
  });
  $('practice-multi').addEventListener('click', () => {
    const count = Number($('practice-count').value) || 3;
    if (connection.send('CREATE_ROOM', { mode: 'MULTI', practice: true, max_players: count })) {
      message('lobby-message', '正在创建练习局…', false);
    }
  });
  $('room-add-bot').addEventListener('click', () => sendRoomBot('ADD'));

  function bindRoomQuery(formId, inputId) {
    $(formId).addEventListener('submit', (event) => {
      event.preventDefault();
      const roomCode = $(inputId).value.trim();
      if (!/^\d{4}$/.test(roomCode)) return message('lobby-message', '请输入 4 位数字房间码。', true);
      message('lobby-message', '正在查询房间…', false);
      connection.send('ROOM_QUERY', { room_code: roomCode });
    });
  }
  bindRoomQuery('join-duel-form', 'join-duel-code');
  bindRoomQuery('join-multi-form', 'join-multi-code');

  $('preview-join').addEventListener('click', () => {
    if (!state.preview || !connection.send('JOIN_ROOM', { room_code: state.preview.code })) return;
    $('preview-join').disabled = true;
    message('preview-message', '正在加入…', false);
  });
  $('preview-cancel').addEventListener('click', () => closeDialog($('room-preview-dialog')));
  $('room-preview-dialog').addEventListener('cancel', (event) => {
    event.preventDefault();
    closeDialog($('room-preview-dialog'));
  });

  document.querySelectorAll('.cancel-match').forEach((button) => {
    button.addEventListener('click', () => {
      if (!state.match || !connection.send('MATCH_CANCEL', { mode: button.dataset.mode })) return;
      state.match.cancelPending = true;
      renderMatch();
    });
  });

  $('start-game').addEventListener('click', () => {
    if (connection.send('START_GAME')) message('room-message', '正在开始对局…', false);
  });
  $('leave-room').addEventListener('click', () => {
    if (connection.send('LEAVE_ROOM')) message('room-message', '正在退出房间…', false);
  });

  document.querySelectorAll('.action-button').forEach((button) => {
    button.addEventListener('click', () => selectAction(button.dataset.act));
  });
  $('confirm-action').addEventListener('click', () => {
    if (!state.game || !state.game.selectedAct) return;
    submitAction(state.game.selectedAct, state.game.selectedTarget);
  });
  $('target-confirm').addEventListener('click', () => {
    if (!state.game || state.game.selectedTarget === null) return message('target-message', '请先选择存活目标。', true);
    submitAction('GUN', state.game.selectedTarget);
  });
  $('target-cancel').addEventListener('click', () => {
    clearSelection();
    renderGame();
  });
  $('target-dialog').addEventListener('cancel', (event) => {
    event.preventDefault();
    clearSelection();
    renderGame();
  });
  $('death-dismiss').addEventListener('click', () => closeDialog($('death-dialog')));

  $('exit-spectate').addEventListener('click', () => {
    if (!state.game || !connection.send('EXIT_SPECTATE')) return;
    state.game.spectateExitPending = true;
    message('spectate-message', '正在退出观战…', false);
    renderActionStatus();
  });

  $('back-to-lobby').addEventListener('click', () => {
    if (!connection.send('BACK_TO_LOBBY')) return;
    state.resultPending = true;
    renderResult();
  });

  $('open-leaderboard').addEventListener('click', () => {
    showView('leaderboard');
    requestLeaderboard();
  });
  $('leaderboard-back').addEventListener('click', () => enterLobby(''));
  document.querySelectorAll('.leaderboard-mode').forEach((button) => {
    button.addEventListener('click', () => {
      state.leaderboard.mode = button.dataset.mode;
      requestLeaderboard();
    });
  });
  document.querySelectorAll('.leaderboard-period').forEach((button) => {
    button.addEventListener('click', () => {
      state.leaderboard.period = button.dataset.period;
      requestLeaderboard();
    });
  });

  function updateClocks() {
    if (state.match && state.view === 'duelMatch') {
      const correctedNow = Date.now() + (state.match.clockOffset || 0);
      const remaining = Math.max(0, Math.ceil((state.match.deadlineMs - correctedNow) / 1000));
      text('duel-match-clock', remaining);
    }
    if (state.game) {
      const game = state.game;
      let urgent = false;
      if (game.deadlineMs !== null && (game.phase === 'choosing' || game.phase === 'submitted' || game.phase === 'spectate')) {
        const correctedNow = Date.now() + game.clockOffset;
        const msLeft = game.deadlineMs - correctedNow;
        const remaining = Math.max(0, Math.ceil(msLeft / 1000));
        text('game-clock', remaining + ' 秒');
        text('target-clock', remaining);
        urgent = remaining > 0 && remaining <= 3;
        if (!game.autoSubmitArmed && !game.locked && !game.submittedThisRound && game.selectedAct && msLeft > 0 && msLeft <= 1000) {
          const targetReady = !(game.mode === 'MULTI' && game.selectedAct === 'GUN' && game.selectedTarget === null);
          if (targetReady) {
            game.autoSubmitArmed = true;
            submitAction(game.selectedAct, game.selectedTarget, true);
          }
        }
      } else if (game.phase === 'result') {
        text('game-clock', '已结算');
      } else {
        text('game-clock', '—');
      }
      const clock = document.querySelector('.round-clock');
      if (clock) clock.classList.toggle('is-urgent', urgent);
      const targetClock = document.querySelector('.target-clock');
      if (targetClock) targetClock.classList.toggle('is-urgent', urgent);
    } else {
      const targetClock = document.querySelector('.target-clock');
      if (targetClock) targetClock.classList.remove('is-urgent');
    }
  }

  switchAuth('login');
  setConnectionStatus('connecting', '正在连接');
  setInterval(updateClocks, 200);
  updateClocks();
  connection.connect();
})();
