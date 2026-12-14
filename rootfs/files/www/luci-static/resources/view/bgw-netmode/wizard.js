'use strict';
'require view';
'require rpc';
'require poll';
'require ui';

/*
 * luci-app-bgw-netmode —— BGW320-505 网络模式向导（三种模式切换）
 *
 * 三个模式卡片（标题 + 一句说明 + 当前命中高亮）+ 一个「应用」按钮：
 *   - 点击卡片选择目标模式；当前生效的模式卡片绿色高亮并带「当前模式」标记。
 *   - 「应用」先弹二次确认（提示会短暂断网），确认后调用 ubus `bgw.netmode.apply`。
 *   - 应用期间每 2 秒轮询 `bgw.netmode.status`，直到当前模式命中目标或超时；
 *     页面显示应用结果（rc + CLI 最后 40 行输出）与最新当前模式。
 *   - 模式 3（AP）会把 lan 改成 DHCP 客户端并停用 dnsmasq，固定管理地址
 *     192.168.1.254 会失效，确认框里有额外提醒。
 *
 * 所有中文文案集中在 TXT 常量，方便以后替换/翻译。
 */

const TXT = {
	title: '网络模式向导',
	subtitle: 'BGW320-505（BCM96858）· 在路由模式（eth0 / sfp0 上联）与 AP 模式之间切换，配置写入 /etc/config/network 与 /etc/config/dhcp',
	currentCard: '当前模式与生效配置',
	chooseCard: '选择网络模式',
	apply: '应用',
	applyingBtn: '正在应用…',
	refresh: '刷新状态',
	refreshed: '状态已刷新',
	currentBadge: '当前模式',
	disabled: '—',
	unknown: '未知',

	// 当前状态表
	rowMode: '当前模式',
	rowWan: 'WAN 口',
	rowPorts: 'br-lan 端口',
	rowLanProto: 'LAN 协议',
	rowDhcp: 'DHCP 服务器',
	rowBoot: '开机重放',
	rowRecord: '模式记录',
	lanStatic: 'static（固定 IP 192.168.1.254/24）',
	lanDhcp: 'dhcp（DHCP 客户端，地址由上游分配）',
	dhcpOn: '启用（dnsmasq 提供 DHCP/RA）',
	dhcpOff: '停用（dnsmasq 已停止/禁用）',
	bootArmed: '已布防（/data/bgw-netmode.auto 存在，开机重放记录模式）',
	bootOff: '未布防（开机不改配置）',
	mismatch: '注意：/data/bgw-netmode 记录为模式 %s，但实际 uci 配置检测为模式 %s；点击「应用」重新应用可修正。',
	wanNone: '无 WAN（wan/wan6 proto %s）',

	// 确认框 / 提示
	confirmTitle: '确认切换网络模式',
	confirmWarn: '切换期间网络会短暂中断，SSH / LuCI 可能断开几秒到几十秒。',
	confirmBody: '将把网络模式从「%s」切换为「%s」。脚本会先备份 /etc/config/network 与 /etc/config/dhcp 到 /data/system/netmode-backup-<时间戳>/，再重写配置并重载 network / dnsmasq / firewall。',
	apWarn: '模式 3（AP）会把 lan 改为 DHCP 客户端并停用 dnsmasq：固定管理地址 192.168.1.254 将失效，管理地址改由上游路由器 DHCP 分配；当前页面会断开，请到上游路由器查到新地址后重新登录。',
	cancel: '取消',
	confirm: '确认切换',
	sameMode: '当前已经是模式 %s，无需切换。',
	noSelection: '尚未读取到当前状态，请先刷新或稍候重试。',
	busy: '正在应用模式 %s，请等待完成后再切换。',
	hint: '切换前会自动备份 network / dhcp 配置；切换后自动 uci commit 并重载 network、dnsmasq、firewall，不会重启设备。当前模式记录在 /data/bgw-netmode。',

	// 应用过程 / 结果
	idle: '选择模式后点击「应用」。切换期间页面会自动轮询当前模式。',
	applying: '正在应用模式 %s：备份配置 → 写入 uci → 重载 network / dnsmasq / firewall，请稍候…',
	appliedWaiting: '模式 %s 配置已提交，正在等待设备恢复并确认当前模式…',
	appliedOk: '模式 %s 已生效。',
	appliedUnconfirmed: '当前模式已切换为模式 %s（应用请求未返回，可能因网络切换中断；请以当前模式为准）。',
	applyFail: '应用失败：',
	waiting: '正在等待设备恢复连接（第 %s 次轮询）…',
	timeout: '等待超时（约 90 秒）。切换可能已生效但当前页面已断开：请刷新页面；若为 AP 模式，请用上游 DHCP 分配的新地址重新登录。',
	reqLost: 'RPC 请求未返回（网络切换导致连接中断）：',
	resultNone: '应用结果：尚未应用',
	resultRunning: '应用结果：进行中…',
	resultOk: '应用结果：成功（rc=0）',
	resultFail: '应用结果：失败（rc=%s）',
	resultPending: '应用结果：状态待确认',
	loadError: '读取网络模式状态失败：',
	refreshError: '刷新状态失败：'
};

const MODE_ORDER = [ 1, 2, 3 ];

const MODE_INFO = {
	1: {
		name: '路由模式（默认）',
		desc: 'eth0 接上游（光猫/路由器），其余网口与 SFP 光笼都并入 LAN。',
		wan: 'eth0（DHCP + DHCPv6）',
		ports: 'eth1 · eth2 · eth3 · eth4 · sfp0',
		lan: '静态 192.168.1.254/24（+ fd00:1::1/64）',
		dhcp: '启用（dnsmasq 在 br-lan 提供 DHCP）'
	},
	2: {
		name: '路由模式（SFP 上联）',
		desc: '用 sfp0（SFP 光笼）接上游，eth0–eth4 全部作为 LAN 交换口。',
		wan: 'sfp0（DHCP + DHCPv6）',
		ports: 'eth0 · eth1 · eth2 · eth3 · eth4',
		lan: '静态 192.168.1.254/24（+ fd00:1::1/64）',
		dhcp: '启用（dnsmasq 在 br-lan 提供 DHCP）'
	},
	3: {
		name: 'AP 模式',
		desc: '作为无线/有线接入点（AP），地址由上游路由器分配，本机不提供 DHCP。',
		wan: '无（wan/wan6 置 proto none）',
		ports: 'eth0 · eth1 · eth2 · eth3 · eth4 · sfp0',
		lan: 'DHCP 客户端（不再固定 192.168.1.254）',
		dhcp: '停用（dhcp.lan.ignore=1，dnsmasq 停用）'
	}
};

const CARD_BASE = 'border:2px solid #ddd;border-radius:6px;padding:10px 14px;margin-bottom:10px;cursor:pointer;background:#fff;transition:border-color .15s,background .15s;';
const MSG_COLORS = {
	info: '#1565c0',
	success: '#2e7d32',
	warning: '#ef6c00',
	danger: '#c62828'
};

const callStatus = rpc.declare({ object: 'bgw.netmode', method: 'status' });
const callApply = rpc.declare({
	object: 'bgw.netmode', method: 'apply',
	params: [ 'mode' ]
});

/* ---------------------------- 工具函数 ---------------------------- */

function errText(err) {
	if (err && err.message)
		return err.message;
	return String(err);
}

function dash(v) {
	if (v === null || v === undefined || v === '')
		return TXT.disabled;
	return (typeof v === 'string') ? v : String(v);
}

function modeTitle(id) {
	const info = MODE_INFO[id];
	return '模式 ' + id + (info ? ' · ' + info.name : '');
}

function kvRow(label, valueNode) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'style': 'width:150px;white-space:nowrap;font-weight:bold' }, label),
		E('td', { 'class': 'td left' }, valueNode)
	]);
}

function card(title, body) {
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, title),
		E('div', { 'class': 'cbi-section-node' }, body)
	]);
}

/* ------------------------------ 视图 ------------------------------ */

return view.extend({
	_st: null,
	_el: null,
	_selected: null,
	_applying: false,
	_applyTarget: null,
	_applyResult: null,
	_applyStart: 0,
	_applyFailCount: 0,
	_applyMessage: '',
	_applyMessageType: 'info',
	_pollFn: null,
	_applyPollFn: null,
	_applyTimer: null,
	_lastError: null,

	load: function() {
		return callStatus().catch(function(err) {
			return { error: errText(err) };
		});
	},

	render: function(st) {
		const el = this._el = {};
		const self = this;

		function ref(id, node) {
			el[id] = node;
			return node;
		}

		function s(id) {
			const node = E('span', { 'id': id }, TXT.disabled);
			el[id] = node;
			return node;
		}

		this._selected = (st && !st.error && st.mode) ? st.mode : null;
		this._applyMessage = TXT.idle;
		this._applyMessageType = 'info';

		/* ---------- 当前模式卡 ---------- */
		const curBadge = ref('cur-badge', E('span', {
			'id': 'cur-badge',
			'style': 'display:inline-block;padding:2px 10px;border-radius:4px;color:#fff;background:#757575;font-weight:bold'
		}, TXT.disabled));

		const curTable = E('table', { 'class': 'table' }, [
			kvRow(TXT.rowMode, curBadge),
			kvRow(TXT.rowWan, s('cur-wan')),
			kvRow(TXT.rowPorts, s('cur-ports')),
			kvRow(TXT.rowLanProto, s('cur-lanproto')),
			kvRow(TXT.rowDhcp, s('cur-dhcp')),
			kvRow(TXT.rowBoot, s('cur-boot')),
			kvRow(TXT.rowRecord, s('cur-record'))
		]);

		const curNote = ref('cur-note', E('p', {
			'id': 'cur-note',
			'class': 'alert-message warning',
			'style': 'display:none;margin-top:8px'
		}, ''));

		const refreshBtn = E('button', {
			'class': 'cbi-button cbi-button-neutral',
			'click': ui.createHandlerFn(this, 'handleRefresh')
		}, TXT.refresh);

		const currentBody = E('div', {}, [
			curTable,
			curNote,
			E('div', { 'style': 'margin-top:10px' }, [ refreshBtn ])
		]);

		/* ---------- 三个模式卡片 ---------- */
		const cards = MODE_ORDER.map(function(id) {
			const info = MODE_INFO[id];
			const radio = E('input', {
				'type': 'radio',
				'id': 'bgw-netmode-radio-' + id,
				'name': 'bgw-netmode-mode',
				'value': String(id),
				'style': 'margin:0;vertical-align:middle'
			});
			el['radio-' + id] = radio;

			const badge = E('span', {
				'id': 'bgw-netmode-badge-' + id,
				'style': 'display:none;padding:2px 8px;border-radius:10px;background:#2e7d32;color:#fff;font-size:12px;font-weight:bold;white-space:nowrap'
			}, TXT.currentBadge);
			el['badge-' + id] = badge;

			const head = E('div', { 'style': 'display:flex;align-items:center;gap:8px;margin-bottom:4px' }, [
				radio,
				E('h3', { 'style': 'margin:0;font-size:16px;flex:1' }, modeTitle(id)),
				badge
			]);

			const body = E('table', { 'class': 'table', 'style': 'margin-top:6px' }, [
				kvRow(TXT.rowWan, info.wan),
				kvRow(TXT.rowPorts, info.ports),
				kvRow(TXT.rowLanProto, info.lan),
				kvRow(TXT.rowDhcp, info.dhcp)
			]);

			const node = E('div', {
				'id': 'bgw-netmode-card-' + id,
				'style': CARD_BASE
			}, [
				head,
				E('p', { 'style': 'margin:6px 0;color:#555' }, info.desc),
				body
			]);
			node.addEventListener('click', L.bind(self.handleSelect, self, id));
			el['card-' + id] = node;
			return node;
		});

		/* ---------- 应用按钮 + 结果区 ---------- */
		const applyBtn = ref('apply-btn', E('button', {
			'class': 'cbi-button cbi-button-negative',
			'id': 'bgw-netmode-apply'
		}, TXT.apply));
		applyBtn.addEventListener('click', L.bind(this.handleApply, this));

		const resultHead = ref('result-head', E('div', {
			'id': 'result-head',
			'style': 'font-weight:bold;margin-top:12px'
		}, TXT.resultNone));
		const resultMsg = ref('result-msg', E('div', {
			'id': 'result-msg',
			'style': 'margin-top:4px;white-space:pre-wrap'
		}, ''));
		const resultOut = ref('result-out', E('pre', {
			'id': 'result-out',
			'style': 'display:none;white-space:pre-wrap;word-break:break-all;font-family:monospace;font-size:12px;max-height:320px;overflow:auto;background:#f5f5f5;padding:8px;border-radius:4px;margin-top:6px'
		}, ''));

		const chooseBody = E('div', {}, [
			E('div', {}, cards),
			E('div', { 'style': 'margin-top:12px' }, [ applyBtn ]),
			E('p', { 'class': 'cbi-section-descr' }, TXT.hint),
			resultHead,
			resultMsg,
			resultOut
		]);

		/* ---------- 组装 ---------- */
		const root = E('div', { 'class': 'cbi-map', 'id': 'bgw-netmode-root' }, [
			E('h2', {}, TXT.title),
			E('div', { 'class': 'cbi-map-descr' }, TXT.subtitle),
			card(TXT.currentCard, currentBody),
			card(TXT.chooseCard, chooseBody)
		]);

		this.updateStatus(st || { error: TXT.disabled });
		this.refreshApplyUi();

		this._pollFn = L.bind(this.pollStatus, this);
		poll.add(this._pollFn, 10);
		window.addEventListener('beforeunload', L.bind(this.stopPoll, this));

		return root;
	},

	/* ------------------------- 状态显示 ------------------------- */

	setText: function(id, v) {
		const node = this._el ? this._el[id] : null;
		if (node)
			node.textContent = dash(v);
	},

	wanText: function(st) {
		if (!st.wan)
			return TXT.wanNone.replace('%s', st.wan_proto || 'none');
		return st.wan + (st.wan_proto ? '（' + st.wan_proto + '）' : '');
	},

	updateStatus: function(st) {
		if (!st || st.error) {
			this.notifyError((st && st.error) ? st.error : 'empty status');
			return;
		}
		this._lastError = null;
		this._st = st;

		/* 当前模式 badge */
		const info = MODE_INFO[st.mode] || {};
		const badge = this._el ? this._el['cur-badge'] : null;
		if (badge) {
			badge.textContent = '模式 ' + st.mode + (info.name ? ' · ' + info.name : '');
			badge.style.background = (st.mode === 3) ? '#ef6c00' : '#2e7d32';
		}

		/* 关键生效值 */
		this.setText('cur-wan', this.wanText(st));
		this.setText('cur-ports', (st.lan_ports && st.lan_ports.length)
			? st.lan_ports.join(' ') : null);
		this.setText('cur-lanproto', st.lan_proto === 'dhcp' ? TXT.lanDhcp
			: (st.lan_proto === 'static' ? TXT.lanStatic : st.lan_proto));
		this.setText('cur-dhcp', st.dhcp_server ? TXT.dhcpOn : TXT.dhcpOff);
		this.setText('cur-boot', st.boot_auto ? TXT.bootArmed : TXT.bootOff);

		// recorded / detected 为 0 表示“无记录 / 未识别”（rpcd 不会返回 null）
		const recNum = Number(st.recorded);
		const detNum = Number(st.detected);
		const hasRec = !isNaN(recNum) && recNum > 0;
		const hasDet = !isNaN(detNum) && detNum > 0;
		this.setText('cur-record', '/data/bgw-netmode=' + (hasRec ? String(recNum) : '无')
			+ '；实际配置检测=' + (hasDet ? String(detNum) : '未知'));

		const note = this._el ? this._el['cur-note'] : null;
		if (note) {
			const mismatch = hasRec && hasDet && recNum !== detNum;
			note.style.display = mismatch ? '' : 'none';
			if (mismatch)
				note.textContent = TXT.mismatch.replace('%s', String(recNum)).replace('%s', String(detNum));
		}

		if (this._selected === null || this._selected === undefined)
			this._selected = st.mode;

		this.updateCardHighlights();
	},

	updateCardHighlights: function() {
		if (!this._el)
			return;
		const curMode = this._st ? this._st.mode : null;
		for (let i = 0; i < MODE_ORDER.length; i++) {
			const id = MODE_ORDER[i];
			const isCur = (curMode === id);
			const isSel = (this._selected === id);
			const node = this._el['card-' + id];
			const radio = this._el['radio-' + id];
			const badge = this._el['badge-' + id];
			if (radio)
				radio.checked = isSel;
			if (badge)
				badge.style.display = isCur ? '' : 'none';
			if (node) {
				if (isCur && isSel)
					node.style.cssText = CARD_BASE + 'border-color:#2e7d32;background:#f1f8e9;box-shadow:0 0 0 2px #90caf9;';
				else if (isCur)
					node.style.cssText = CARD_BASE + 'border-color:#2e7d32;background:#f1f8e9;';
				else if (isSel)
					node.style.cssText = CARD_BASE + 'border-color:#1565c0;background:#e3f2fd;';
				else
					node.style.cssText = CARD_BASE + 'border-color:#ddd;background:#fff;';
			}
		}
	},

	notifyError: function(msg) {
		if (this._lastError === msg)
			return;
		this._lastError = msg;
		ui.addNotification(null, E('p', {}, TXT.loadError + msg), 'danger');
	},

	/* ------------------------- 应用结果区 ------------------------- */

	setApplyMessage: function(msg, type) {
		this._applyMessage = msg || '';
		this._applyMessageType = type || 'info';
		this.refreshApplyUi();
	},

	resultRc: function() {
		const r = this._applyResult;
		return (r && r.rc !== null && r.rc !== undefined) ? String(r.rc) : '?';
	},

	resultShort: function() {
		const r = this._applyResult;
		if (!r)
			return '';
		let s = 'rc=' + this.resultRc();
		if (r.error)
			s += '，' + r.error;
		if (r.output) {
			const lines = String(r.output).trim().split('\n');
			if (lines.length && lines[lines.length - 1])
				s += '：' + lines[lines.length - 1];
		}
		return s;
	},

	refreshApplyUi: function() {
		if (!this._el)
			return;
		const btn = this._el['apply-btn'];
		if (btn) {
			btn.disabled = !!this._applying;
			btn.textContent = this._applying ? TXT.applyingBtn : TXT.apply;
		}

		const msg = this._el['result-msg'];
		if (msg) {
			msg.textContent = this._applyMessage || '';
			msg.style.color = MSG_COLORS[this._applyMessageType] || '';
		}

		const head = this._el['result-head'];
		let headText = TXT.resultNone;
		let headColor = '';
		if (this._applying) {
			headText = TXT.resultRunning;
			headColor = MSG_COLORS.info;
		} else if (this._applyMessageType === 'success') {
			headText = TXT.resultOk;
			headColor = MSG_COLORS.success;
		} else if (this._applyMessageType === 'danger') {
			headText = TXT.resultFail.replace('%s', this.resultRc());
			headColor = MSG_COLORS.danger;
		} else if (this._applyMessageType === 'warning') {
			headText = TXT.resultPending;
			headColor = MSG_COLORS.warning;
		}
		if (head) {
			head.textContent = headText;
			head.style.color = headColor;
		}

		const out = this._el['result-out'];
		if (out) {
			const txt = (this._applyResult && this._applyResult.output)
				? String(this._applyResult.output) : '';
			out.textContent = txt;
			out.style.display = txt ? '' : 'none';
		}
	},

	/* ------------------------- 轮询 ------------------------- */

	pollStatus: function() {
		if (!document.getElementById('bgw-netmode-root')) {
			this.stopPoll();
			return;
		}
		if (this._applying)
			return;
		return callStatus().then(L.bind(function(st) {
			if (st && !st.error)
				this.updateStatus(st);
		}, this)).catch(function() {});
	},

	// 应用期间每 2 秒轮询一次，直到当前模式命中目标或超时（约 90 秒）
	pollApply: function() {
		if (!document.getElementById('bgw-netmode-root')) {
			this.stopApplyPoll();
			return Promise.resolve();
		}
		return callStatus().then(L.bind(function(st) {
			if (!st || st.error)
				return;
			this.updateStatus(st);
			if (this._applying && this._applyTarget !== null && st.mode === this._applyTarget) {
				this._applying = false;
				this.stopApplyPoll();
				if (this._applyResult && this._applyResult.ok === true && this._applyResult.rc === 0) {
					const okMsg = TXT.appliedOk.replace('%s', String(st.mode));
					this.setApplyMessage(okMsg, 'success');
					ui.addNotification(null, E('p', {}, okMsg), 'info');
				} else if (this._applyResult && this._applyResult.rc > 0) {
					this.setApplyMessage(TXT.applyFail + this.resultShort(), 'danger');
				} else {
					const msg = TXT.appliedUnconfirmed.replace('%s', String(st.mode));
					this.setApplyMessage(msg, 'warning');
					ui.addNotification(null, E('p', {}, msg), 'info');
				}
				return;
			}
			if (this._applying && this._applyResult && this._applyResult.ok === true)
				this.setApplyMessage(TXT.appliedWaiting.replace('%s', String(this._applyTarget)), 'info');
		}, this)).catch(L.bind(function() {
			if (!this._applying)
				return;
			this._applyFailCount++;
			this.setApplyMessage(TXT.waiting.replace('%s', String(this._applyFailCount)), 'warning');
		}, this)).then(L.bind(function() {
			if (this._applying && (Date.now() - this._applyStart) > 90000) {
				this._applying = false;
				this.stopApplyPoll();
				this.setApplyMessage(TXT.timeout, 'warning');
			}
		}, this));
	},

	stopApplyPoll: function() {
		if (this._applyPollFn) {
			poll.remove(this._applyPollFn);
			this._applyPollFn = null;
		}
		if (this._applyTimer) {
			window.clearTimeout(this._applyTimer);
			this._applyTimer = null;
		}
	},

	stopPoll: function() {
		this.stopApplyPoll();
		if (this._pollFn) {
			poll.remove(this._pollFn);
			this._pollFn = null;
		}
	},

	/* ------------------------- 交互动作 ------------------------- */

	handleSelect: function(id) {
		if (this._applying) {
			this.updateCardHighlights();
			ui.addNotification(null, E('p', {}, TXT.busy.replace('%s', String(this._applyTarget))), 'info');
			return;
		}
		if (this._selected === id)
			return;
		this._selected = id;
		this.updateCardHighlights();
	},

	handleRefresh: function() {
		return callStatus().then(L.bind(function(st) {
			if (st && st.error) {
				this.notifyError(st.error);
				return;
			}
			this._lastError = null;
			this.updateStatus(st);
			ui.addNotification(null, E('p', {}, TXT.refreshed), 'info');
		}, this)).catch(L.bind(function(err) {
			ui.addNotification(null, E('p', {}, TXT.refreshError + errText(err)), 'danger');
		}, this));
	},

	handleApply: function() {
		if (this._applying)
			return;
		const target = this._selected;
		const current = (this._st && this._st.mode) ? this._st.mode : null;
		if (target === null || target === undefined) {
			ui.addNotification(null, E('p', {}, TXT.noSelection), 'danger');
			return;
		}
		if (current === target) {
			ui.addNotification(null, E('p', {}, TXT.sameMode.replace('%s', String(target))), 'info');
			return;
		}

		const fromTitle = current ? modeTitle(current) : TXT.unknown;
		const toTitle = modeTitle(target);
		const body = [
			E('p', { 'class': 'alert-message warning' }, TXT.confirmWarn),
			E('p', {}, TXT.confirmBody.replace('%s', fromTitle).replace('%s', toTitle))
		];
		if (target === 3)
			body.push(E('p', { 'class': 'alert-message warning' }, TXT.apWarn));
		body.push(E('div', { 'class': 'right' }, [
			E('button', { 'class': 'btn', 'click': ui.hideModal }, TXT.cancel),
			E('button', {
				'class': 'btn cbi-button-negative',
				'click': L.bind(function() {
					ui.hideModal();
					this.doApply(target);
				}, this)
			}, TXT.confirm)
		]));
		ui.showModal(TXT.confirmTitle, body);
	},

	doApply: function(mode) {
		this._applying = true;
		this._applyTarget = mode;
		this._applyResult = null;
		this._applyStart = Date.now();
		this._applyFailCount = 0;
		this.setApplyMessage(TXT.applying.replace('%s', String(mode)), 'info');

		if (!this._applyPollFn) {
			this._applyPollFn = L.bind(this.pollApply, this);
			poll.add(this._applyPollFn, 2);
		}
		// 兜底超时：即使 RPC/轮询请求挂起（网络已断）也能在 90 秒后结束等待
		if (this._applyTimer)
			window.clearTimeout(this._applyTimer);
		this._applyTimer = window.setTimeout(L.bind(function() {
			if (this._applying) {
				this._applying = false;
				this.stopApplyPoll();
				this.setApplyMessage(TXT.timeout, 'warning');
			}
		}, this), 90000);
		// 立即查一次，再发起 apply
		this.pollApply();

		return callApply(String(mode)).then(L.bind(function(res) {
			this._applyResult = res || { ok: false, rc: -1, output: '' };
			if (!this._applyResult.ok || this._applyResult.rc !== 0) {
				this._applying = false;
				this.stopApplyPoll();
				const msg = TXT.applyFail + this.resultShort();
				this.setApplyMessage(msg, 'danger');
				ui.addNotification(null, E('p', {}, msg), 'danger');
				return;
			}
			// apply 成功返回：若状态轮询已确认命中目标，直接给成功文案；
			// 否则等待 2 秒轮询确认当前模式。
			const cur = (this._st && this._st.mode) ? this._st.mode : null;
			if (!this._applying && cur === this._applyTarget) {
				this.setApplyMessage(TXT.appliedOk.replace('%s', String(this._applyTarget)), 'success');
			} else {
				if (this._applying)
					this.setApplyMessage(TXT.appliedWaiting.replace('%s', String(mode)), 'info');
				this.pollApply();
			}
		}, this)).catch(L.bind(function(err) {
			// 网络切换可能让本次 RPC 无响应；继续由 2 秒轮询确认设备是否恢复
			const txt = TXT.reqLost + errText(err);
			if (this._applying) {
				this._applyResult = { ok: false, rc: -1, output: txt };
				this.setApplyMessage(TXT.waiting.replace('%s', '1'), 'warning');
				this.pollApply();
			} else {
				if (!this._applyResult)
					this._applyResult = { ok: null, rc: -1, output: txt };
				this.refreshApplyUi();
			}
		}, this));
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
