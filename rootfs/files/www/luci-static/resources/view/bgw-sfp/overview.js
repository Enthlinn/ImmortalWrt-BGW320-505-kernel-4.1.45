'use strict';
'require view';
'require rpc';
'require poll';
'require ui';

/*
 * luci-app-bgw-sfp —— BGW320-505 SFP+/AE 光笼单页
 * 所有中文文案集中在 TXT 常量，方便以后替换/翻译。
 */

const TXT = {
	title: 'SFP / 10G 光笼',
	subtitle: 'BGW320-505（BCM96858）· sfp0 SFP+ 光笼状态、模块 EEPROM、光口寄存器、PSP 与工作模式切换',
	loadError: '读取状态失败：',
	rescan: '重新扫描模块',
	rescanOk: '模块扫描完成',
	diag: '导出诊断',
	diagRunning: '正在生成诊断包…',
	diagDone: '诊断已生成：',
	diagFail: '导出诊断失败：',
	modeTitle: '切换工作模式',
	modeApply: '应用模式',
	modeConfirmTitle: '确认切换工作模式',
	modeConfirmWarn: '切换会重启设备！',
	modeConfirmBody: '将把 /data/bgw-wan-mode 从「%s」切换为「%s」，并调用 /usr/sbin/bgw-wan-mode。设备会立即重启，SSH 与 LuCI 会短暂断开。',
	modeSame: '当前已经是该模式，无需切换。',
	modeSubmitted: '模式切换已提交：%s。设备将在约 1 秒后重启。',
	modeFail: '模式切换失败：',
	cancel: '取消',
	confirm: '确认切换并重启',
	wanSave: '保存 WAN 配置',
	wanSaved: 'WAN 配置已保存并触发 network reload。',
	wanSaveFail: '保存 WAN 配置失败：',
	wanStaticHint: '选择 static 时必须填写 IP 与掩码；gateway 可留空。',
	notWanMode: '当前不是 wan-ae* 模式，WAN 配置不可用。',
	statusCard: '状态',
	moduleCard: 'SFP+ 模块',
	opticalCard: '光口寄存器',
	pspCard: 'PSP（持久化启动参数）',
	opsCard: '操作',
	wanCard: 'WAN 配置（仅 wan-ae* 模式）',
	curMode: '当前模式',
	services: '服务状态',
	sfp0Link: 'sfp0 链路',
	traffic: '收发统计',
	uptime: '运行时间',
	present: '在位',
	absent: '未检测到',
	yes: '是',
	no: '否',
	carrier: '载波',
	speed: '速率',
	operstate: 'operstate',
	mtu: 'MTU',
	master: '桥成员',
	rxBytes: '接收字节',
	txBytes: '发送字节',
	rxErrors: '接收错误',
	txErrors: '发送错误',
	rxPackets: '接收包',
	txPackets: '发送包',
	identifier: '标识（byte0）',
	encoding: '编码（byte2）',
	rate: '速率代码（byte1）',
	connector: '连接器（byte1）',
	encodingSff: 'SFF 编码（byte11）',
	bitrate: '标称速率（byte12）',
	vendor: '厂商（byte20）',
	pn: '型号 PN（byte40）',
	sn: '序列号 SN（byte68）',
	date: '生产日期（byte84）',
	raw: '原始 32 字节',
	bus: 'I2C 总线',
	proto: '协议',
	ipaddr: 'IP 地址',
	netmask: '子网掩码',
	gateway: '网关',
	wanHint: '保存后会执行 uci commit network 与 ubus call network reload。',
	disabled: '—'
};

const MODE_DESC = {
	'gbe': '原生 GBE WAN（SFP 笼不启用）',
	'lan-ae': '1G AE · LAN（sfp0 进 br-lan）',
	'wan-ae': '1G AE · WAN（sfp0）',
	'pon': 'PON 光纤（实验性）',
	'lan-ae25': '2.5G AE · LAN（sfp0 进 br-lan）',
	'wan-ae25': '2.5G AE · WAN（sfp0）',
	'lan-ae10': '10G AE · LAN（sfp0 进 br-lan）',
	'wan-ae10': '10G AE · WAN（sfp0）'
};

const callStatus = rpc.declare({ object: 'luci.bgw-sfp', method: 'status' });
const callScan = rpc.declare({ object: 'luci.bgw-sfp', method: 'scan' });
const callDiag = rpc.declare({ object: 'luci.bgw-sfp', method: 'diag' });
const callSetMode = rpc.declare({ object: 'luci.bgw-sfp', method: 'set_mode', params: [ 'mode' ] });
const callWanSet = rpc.declare({
	object: 'luci.bgw-sfp', method: 'wan_set',
	params: [ 'proto', 'ipaddr', 'netmask', 'gateway' ]
});

/* ---------------------------- 工具函数 ---------------------------- */

function dash(v) {
	if (v === null || v === undefined || v === '')
		return TXT.disabled;
	return (typeof v === 'string') ? v : String(v);
}

function fmtBytes(n) {
	if (n === null || n === undefined)
		return TXT.disabled;
	const units = [ 'B', 'KiB', 'MiB', 'GiB', 'TiB' ];
	let v = Number(n), i = 0;
	while (v >= 1024 && i < units.length - 1) {
		v /= 1024;
		i++;
	}
	return (i === 0 ? v.toFixed(0) : v.toFixed(2)) + ' ' + units[i];
}

function fmtUptime(s) {
	if (s === null || s === undefined || isNaN(Number(s)))
		return TXT.disabled;
	s = Math.floor(Number(s));
	const d = Math.floor(s / 86400);
	const h = Math.floor((s % 86400) / 3600);
	const m = Math.floor((s % 3600) / 60);
	const sec = s % 60;
	const out = [];
	if (d) out.push(d + ' 天');
	if (h) out.push(h + ' 小时');
	if (m) out.push(m + ' 分');
	out.push(sec + ' 秒');
	return out.join(' ');
}

function fmtSpeed(v) {
	if (v === null || v === undefined || v === '')
		return TXT.disabled;
	const n = Number(v);
	if (!isNaN(n) && n >= 1000)
		return v + ' Mbps（' + (n / 1000) + ' Gbps）';
	return v + ' Mbps';
}

function fmtBitrate(code, mbps) {
	if (code === null || code === undefined)
		return TXT.disabled;
	if (mbps === null || mbps === undefined)
		return code;
	return code + ' → ' + (mbps / 1000).toFixed(1) + ' Gbps';
}

function fmtDate(code) {
	if (code === null || code === undefined || code === '')
		return TXT.disabled;
	const m = String(code).match(/^(\d{2})(\d{2})(\d{2})$/);
	if (m)
		return code + '（20' + m[1] + '-' + m[2] + '-' + m[3] + '）';
	return code;
}

function kvRow(label, valueNode) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'style': 'width:210px;white-space:nowrap;font-weight:bold' }, label),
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
	_state: null,
	_el: null,
	_pollFn: null,
	_lastError: null,
	_wanDirty: false,

	load: function() {
		return callStatus().catch(L.bind(function(err) {
			return { error: (err && err.message) ? err.message : String(err) };
		}, this));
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

		/* ---------- 状态卡 ---------- */
		const modeBadge = ref('sfp-mode', E('span', {
			'id': 'sfp-mode',
			'style': 'display:inline-block;padding:2px 10px;border-radius:4px;color:#fff;background:#757575;font-weight:bold'
		}, TXT.disabled));

		const statusBody = E('table', { 'class': 'table' }, [
			kvRow(TXT.curMode, modeBadge),
			kvRow(TXT.services, ref('sfp-mods', E('span', { 'id': 'sfp-mods' }, TXT.disabled))),
			kvRow(TXT.sfp0Link, E('span', {}, [
				E('span', {}, TXT.present + '：'), s('sfp-sfp0-present'),
				E('span', {}, '　' + TXT.carrier + '：'), s('sfp-carrier'),
				E('span', {}, '　' + TXT.speed + '：'), s('sfp-speed'),
				E('span', {}, '　' + TXT.operstate + '：'), s('sfp-operstate'),
				E('span', {}, '　' + TXT.mtu + '：'), s('sfp-mtu'),
				E('span', {}, '　' + TXT.master + '：'), s('sfp-master')
			])),
			kvRow(TXT.traffic, E('span', {}, [
				E('span', {}, TXT.rxBytes + '：'), s('sfp-rx-bytes'),
				E('span', {}, '　' + TXT.txBytes + '：'), s('sfp-tx-bytes'),
				E('br'),
				E('span', {}, TXT.rxErrors + '：'), s('sfp-rx-errors'),
				E('span', {}, '　' + TXT.txErrors + '：'), s('sfp-tx-errors'),
				E('span', {}, '　' + TXT.rxPackets + '：'), s('sfp-rx-packets'),
				E('span', {}, '　' + TXT.txPackets + '：'), s('sfp-tx-packets')
			])),
			kvRow(TXT.uptime, s('sfp-uptime'))
		]);

		/* ---------- 模块卡 ---------- */
		const moduleBody = E('div', {}, [
			E('p', {}, [
				E('strong', {}, TXT.present + '：'),
				ref('sfp-mod-present', E('span', { 'id': 'sfp-mod-present' }, TXT.disabled)),
				E('span', {}, '　' + TXT.bus + '：'),
				ref('sfp-mod-bus', E('span', { 'id': 'sfp-mod-bus' }, TXT.disabled))
			]),
			E('table', { 'class': 'table' }, [
				kvRow(TXT.identifier, s('sfp-mod-identifier')),
				kvRow(TXT.encoding, s('sfp-mod-encoding')),
				kvRow(TXT.rate, s('sfp-mod-rate')),
				kvRow(TXT.connector, s('sfp-mod-connector')),
				kvRow(TXT.encodingSff, s('sfp-mod-encoding-sff')),
				kvRow(TXT.bitrate, s('sfp-mod-bitrate')),
				kvRow(TXT.vendor, s('sfp-mod-vendor')),
				kvRow(TXT.pn, s('sfp-mod-pn')),
				kvRow(TXT.sn, s('sfp-mod-sn')),
				kvRow(TXT.date, s('sfp-mod-date')),
				kvRow(TXT.raw, E('code', {
					'id': 'sfp-mod-raw',
					'style': 'word-break:break-all;font-family:monospace;font-size:12px'
				}, TXT.disabled))
			])
		]);

		/* ---------- 光口卡 ---------- */
		const lifKeys = [
			[ 'SERDES_STATUS', 'SERDES_STATUS' ],
			[ 'INT_STATUS', 'INT_STATUS' ],
			[ 'aligncsqq', 'aligncsqq' ],
			[ 'TX_PKT_CNT', 'TX_PKT_CNT' ],
			[ 'RX_AGG_GOOD_FRM', 'RX_AGG_GOOD_FRM' ],
			[ 'RX_AGG_GOOD_BYTE', 'RX_AGG_GOOD_BYTE' ],
			[ 'RX_AGG_ERR_FRM', 'RX_AGG_ERR_FRM' ]
		];
		const lifRows = lifKeys.map(function(k) {
			return kvRow(k[1], s('sfp-lif-' + k[0]));
		});
		const opticalBody = E('table', { 'class': 'table' }, lifRows);

		/* ---------- PSP 卡 ---------- */
		const pspBody = E('table', { 'class': 'table' }, [
			kvRow('RdpaWanType', s('sfp-psp-RdpaWanType')),
			kvRow('WanOEMac', s('sfp-psp-WanOEMac')),
			kvRow('WanRate', s('sfp-psp-WanRate'))
		]);

		/* ---------- 操作卡 ---------- */
		const diagResult = ref('sfp-diag-result', E('div', {
			'id': 'sfp-diag-result',
			'style': 'margin-top:8px;font-family:monospace;font-size:12px;word-break:break-all'
		}, ''));

		const modeSelect = ref('sfp-mode-select', E('select', {
			'id': 'sfp-mode-select',
			'class': 'cbi-input-select',
			'style': 'min-width:320px'
		}, (st && st.modes ? st.modes : Object.keys(MODE_DESC)).map(function(m) {
			return E('option', { 'value': m }, m + ' — ' + (MODE_DESC[m] || ''));
		})));

		modeSelect.addEventListener('change', function() {
			self._modeTouched = true;
		});

		const opsBody = E('div', {}, [
			E('div', { 'style': 'margin-bottom:12px' }, [
				E('button', {
					'class': 'cbi-button cbi-button-action',
					'click': ui.createHandlerFn(this, 'handleRescan')
				}, TXT.rescan),
				E('button', {
					'class': 'cbi-button cbi-button-neutral',
					'style': 'margin-left:8px',
					'click': ui.createHandlerFn(this, 'handleDiag')
				}, TXT.diag),
				diagResult
			]),
			E('div', { 'style': 'border-top:1px solid #ddd;padding-top:12px' }, [
				E('p', { 'style': 'font-weight:bold;margin-bottom:6px' }, TXT.modeTitle),
				E('div', {}, [
					modeSelect,
					E('button', {
						'class': 'cbi-button cbi-button-negative',
						'style': 'margin-left:8px',
						'click': ui.createHandlerFn(this, 'handleApplyMode')
					}, TXT.modeApply)
				]),
				E('p', { 'class': 'cbi-section-descr' }, '⚠ ' + TXT.modeConfirmWarn + ' 切换会调用 /usr/sbin/bgw-wan-mode 并重启设备。')
			])
		]);

		/* ---------- WAN 卡 ---------- */
		const protoSel = ref('sfp-wan-proto', E('select', {
			'id': 'sfp-wan-proto', 'class': 'cbi-input-select'
		}, [
			E('option', { 'value': 'static' }, 'static（静态 IP）'),
			E('option', { 'value': 'dhcp' }, 'dhcp（自动获取）'),
			E('option', { 'value': 'none' }, 'none（不配置协议）')
		]));

		const ipInput = ref('sfp-wan-ip', E('input', {
			'id': 'sfp-wan-ip', 'class': 'cbi-input-text', 'type': 'text',
			'placeholder': '192.0.2.2', 'style': 'width:200px'
		}));
		const maskInput = ref('sfp-wan-mask', E('input', {
			'id': 'sfp-wan-mask', 'class': 'cbi-input-text', 'type': 'text',
			'placeholder': '255.255.255.0', 'style': 'width:200px'
		}));
		const gwInput = ref('sfp-wan-gw', E('input', {
			'id': 'sfp-wan-gw', 'class': 'cbi-input-text', 'type': 'text',
			'placeholder': '192.0.2.3', 'style': 'width:200px'
		}));

		const markWanDirty = function() { self._wanDirty = true; };
		protoSel.addEventListener('change', markWanDirty);
		ipInput.addEventListener('input', markWanDirty);
		maskInput.addEventListener('input', markWanDirty);
		gwInput.addEventListener('input', markWanDirty);

		const wanCard = E('div', { 'id': 'sfp-wan-card' }, [
			E('table', { 'class': 'table' }, [
				kvRow(TXT.proto, protoSel),
				kvRow(TXT.ipaddr, ipInput),
				kvRow(TXT.netmask, maskInput),
				kvRow(TXT.gateway, gwInput),
				kvRow('', E('button', {
					'class': 'cbi-button cbi-button-action',
					'click': ui.createHandlerFn(this, 'handleWanSave')
				}, TXT.wanSave))
			]),
			E('p', { 'class': 'cbi-section-descr' }, TXT.wanHint),
			E('p', { 'class': 'cbi-section-descr' }, TXT.wanStaticHint)
		]);
		const wanSection = ref('sfp-wan-section', card(TXT.wanCard, wanCard));

		/* ---------- 组装 ---------- */
		const root = E('div', { 'class': 'cbi-map', 'id': 'bgw-sfp-root' }, [
			E('h2', {}, TXT.title),
			E('div', { 'class': 'cbi-map-descr' }, TXT.subtitle),
			card(TXT.statusCard, statusBody),
			card(TXT.moduleCard, moduleBody),
			card(TXT.opticalCard, opticalBody),
			card(TXT.pspCard, pspBody),
			card(TXT.opsCard, opsBody),
			wanSection
		]);

		this.updateState(st || { error: TXT.disabled });

		this._pollFn = L.bind(this.pollStatus, this);
		poll.add(this._pollFn, 10);
		window.addEventListener('beforeunload', L.bind(this.stopPoll, this));

		return root;
	},

	/* ------------------------- 状态刷新 ------------------------- */

	setText: function(id, v) {
		const node = this._el ? this._el[id] : null;
		if (node)
			node.textContent = dash(v);
	},

	updateState: function(st) {
		if (!st || st.error) {
			this.notifyError((st && st.error) ? st.error : 'empty status');
			return;
		}
		this._lastError = null;
		this._state = st;

		/* 模式 badge */
		const modeNode = this._el['sfp-mode'];
		const mode = st.mode || '';
		if (modeNode) {
			modeNode.textContent = dash(mode);
			modeNode.style.background = /^wan-ae/.test(mode) ? '#1565c0'
				: (/^lan-ae/.test(mode) ? '#2e7d32' : '#757575');
		}

		/* 服务状态 */
		const mods = st.mods || {};
		const modText = [ 'bcmepon', 'pmd', 'rdpa_mw' ].map(function(m) {
			return m + (mods[m] ? ' ✓' : ' ✗');
		}).join(' / ');
		this.setText('sfp-mods', modText);
		if (this._el['sfp-mods'])
			this._el['sfp-mods'].style.color = (mods.bcmepon && mods.pmd) ? '' : '#c62828';

		/* sfp0 */
		const e = st.sfp0 || st.eth5 || {};
		this.setText('sfp-sfp0-present', e.present ? TXT.yes : TXT.no);
		this.setText('sfp-carrier', e.carrier);
		this.setText('sfp-speed', fmtSpeed(e.speed));
		this.setText('sfp-operstate', e.operstate);
		this.setText('sfp-mtu', e.mtu);
		this.setText('sfp-master', e.master ? e.master : '无');
		this.setText('sfp-rx-bytes', fmtBytes(e.rx_bytes));
		this.setText('sfp-tx-bytes', fmtBytes(e.tx_bytes));
		this.setText('sfp-rx-errors', e.rx_errors);
		this.setText('sfp-tx-errors', e.tx_errors);
		this.setText('sfp-rx-packets', e.rx_packets);
		this.setText('sfp-tx-packets', e.tx_packets);
		this.setText('sfp-uptime', fmtUptime(st.uptime));

		this.updateModule(st.module);

		/* 光口 */
		const lif = st.lif || {};
		[ 'SERDES_STATUS', 'INT_STATUS', 'aligncsqq', 'TX_PKT_CNT',
		  'RX_AGG_GOOD_FRM', 'RX_AGG_GOOD_BYTE', 'RX_AGG_ERR_FRM' ].forEach(function(k) {
			this.setText('sfp-lif-' + k, lif[k]);
		}, this);

		/* PSP */
		const psp = st.psp || {};
		this.setText('sfp-psp-RdpaWanType', psp.RdpaWanType);
		this.setText('sfp-psp-WanOEMac', psp.WanOEMac);
		this.setText('sfp-psp-WanRate', psp.WanRate);

		/* WAN 卡：仅 wan-ae* 显示 */
		const wanSection = this._el['sfp-wan-section'];
		const wanVisible = /^wan-ae/.test(mode);
		if (wanSection)
			wanSection.style.display = wanVisible ? '' : 'none';

		if (wanVisible && !this._wanDirty && st.wan) {
			const w = st.wan;
			const set = (id, v) => {
				const n = this._el[id];
				if (n && document.activeElement !== n)
					n.value = (v === null || v === undefined) ? '' : v;
			};
			set('sfp-wan-proto', w.proto || 'none');
			set('sfp-wan-ip', w.ipaddr);
			set('sfp-wan-mask', w.netmask);
			set('sfp-wan-gw', w.gateway);
		}

		/* 模式下拉：首次填充当前值，之后不覆盖用户未提交的选择 */
		const sel = this._el['sfp-mode-select'];
		if (sel && !this._modeTouched && mode)
			sel.value = mode;
	},

	updateModule: function(m) {
		m = m || {};
		this.setText('sfp-mod-present', m.present ? TXT.yes : TXT.absent);
		this.setText('sfp-mod-bus', m.bus === null || m.bus === undefined
			? TXT.disabled
			: ('bus' + m.bus + ' / ' + dash(m.addr)));
		this.setText('sfp-mod-identifier',
			m.identifier ? (m.identifier + (m.identifier_name ? '（' + m.identifier_name + '）' : '')) : null);
		this.setText('sfp-mod-encoding', m.encoding);
		this.setText('sfp-mod-rate', m.rate);
		this.setText('sfp-mod-connector', m.connector);
		this.setText('sfp-mod-encoding-sff', m.encoding_sff);
		this.setText('sfp-mod-bitrate', fmtBitrate(m.bitrate_code, m.bitrate_mbps));
		this.setText('sfp-mod-vendor', m.vendor);
		this.setText('sfp-mod-pn', m.pn);
		this.setText('sfp-mod-sn', m.sn);
		this.setText('sfp-mod-date', fmtDate(m.date));

		const raw = this._el['sfp-mod-raw'];
		if (raw)
			raw.textContent = dash(m.raw);
	},

	notifyError: function(msg) {
		if (this._lastError === msg)
			return;
		this._lastError = msg;
		ui.addNotification(null, E('p', {}, TXT.loadError + msg), 'danger');
	},

	pollStatus: function() {
		if (!document.getElementById('bgw-sfp-root')) {
			this.stopPoll();
			return;
		}
		return callStatus().then(L.bind(this.updateState, this)).catch(function() {});
	},

	stopPoll: function() {
		if (this._pollFn) {
			poll.remove(this._pollFn);
			this._pollFn = null;
		}
	},

	/* ------------------------- 交互动作 ------------------------- */

	handleRescan: function() {
		return callScan().then(L.bind(function(res) {
			if (res && res.error) {
				ui.addNotification(null, E('p', {}, TXT.loadError + res.error), 'danger');
				return;
			}
			this.updateModule(res);
			if (this._state)
				this._state.module = res;
			ui.addNotification(null, E('p', {}, TXT.rescanOk), 'info');
		}, this)).catch(L.bind(function(err) {
			ui.addNotification(null, E('p', {}, TXT.loadError + ((err && err.message) || err)), 'danger');
		}, this));
	},

	handleDiag: function() {
		const out = this._el['sfp-diag-result'];
		if (out)
			out.textContent = TXT.diagRunning;
		return callDiag().then(L.bind(function(res) {
			if (res && res.error) {
				if (out) out.textContent = TXT.diagFail + res.error;
				ui.addNotification(null, E('p', {}, TXT.diagFail + res.error), 'danger');
				return;
			}
			const msg = TXT.diagDone + res.path + '（' + res.size + ' 字节）';
			if (out) out.textContent = msg;
			ui.addNotification(null, E('p', {}, msg), 'info');
		}, this)).catch(L.bind(function(err) {
			const msg = TXT.diagFail + ((err && err.message) || err);
			if (out) out.textContent = msg;
			ui.addNotification(null, E('p', {}, msg), 'danger');
		}, this));
	},

	handleApplyMode: function() {
		const sel = this._el['sfp-mode-select'];
		if (!sel)
			return;
		const target = sel.value;
		const current = (this._state && this._state.mode) ? this._state.mode : '';

		if (target === current) {
			ui.addNotification(null, E('p', {}, TXT.modeSame), 'info');
			return;
		}

		ui.showModal(TXT.modeConfirmTitle, [
			E('p', { 'class': 'alert-message warning' }, TXT.modeConfirmWarn),
			E('p', {}, TXT.modeConfirmBody
				.replace('%s', current || '未知')
				.replace('%s', target + '（' + (MODE_DESC[target] || '') + '）')),
			E('div', { 'class': 'right' }, [
				E('button', { 'class': 'btn', 'click': ui.hideModal }, TXT.cancel),
				E('button', {
					'class': 'btn cbi-button-negative',
					'click': L.bind(function() {
						ui.hideModal();
						this.doSetMode(target);
					}, this)
				}, TXT.confirm)
			])
		]);
	},

	doSetMode: function(mode) {
		return callSetMode(mode).then(L.bind(function(res) {
			if (res && res.error) {
				ui.addNotification(null, E('p', {}, TXT.modeFail + res.error), 'danger');
				return;
			}
			ui.addNotification(null, E('p', {}, TXT.modeSubmitted.replace('%s', mode)), 'info');
		}, this)).catch(L.bind(function(err) {
			ui.addNotification(null, E('p', {}, TXT.modeFail + ((err && err.message) || err)), 'danger');
		}, this));
	},

	handleWanSave: function() {
		const proto = this._el['sfp-wan-proto'].value;
		const ip = this._el['sfp-wan-ip'].value.trim();
		const mask = this._el['sfp-wan-mask'].value.trim();
		const gw = this._el['sfp-wan-gw'].value.trim();

		if (proto === 'static') {
			if (!ip || !mask) {
				ui.addNotification(null, E('p', {}, TXT.wanSaveFail + 'static 模式需要 IP 与掩码'), 'danger');
				return;
			}
		}

		return callWanSet(proto, ip, mask, gw).then(L.bind(function(res) {
			if (res && res.error) {
				ui.addNotification(null, E('p', {}, TXT.wanSaveFail + res.error), 'danger');
				return;
			}
			this._wanDirty = false;
			ui.addNotification(null, E('p', {}, TXT.wanSaved), 'info');
			this.pollStatus();
		}, this)).catch(L.bind(function(err) {
			ui.addNotification(null, E('p', {}, TXT.wanSaveFail + ((err && err.message) || err)), 'danger');
		}, this));
	},

	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
