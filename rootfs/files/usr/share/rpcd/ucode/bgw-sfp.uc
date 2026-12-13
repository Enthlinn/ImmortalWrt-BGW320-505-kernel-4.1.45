#!/usr/bin/ucode
// SPDX-License-Identifier: Apache-2.0
// luci-app-bgw-sfp —— BGW320-505 (BCM96858) SFP+/AE 光笼调试后端
//
// 注册 ubus 对象 luci.bgw-sfp，方法：status / scan / set_mode / diag /
// wan_get / wan_set。所有方法都自行 try/catch，失败一律返回 { error: "..." }，
// 绝不让异常穿透到 ubus 调用方。
//
// 只复用板上既有工具，不新造二进制：
//   /usr/lib/bgw/ae-tools/{i2cscan,lifstat,psptool}   （/data/ae-tools 为兼容回退）
//   /data/ae-tools/sfpprobe                            （仅用于读 EEPROM 32 字节窗口）
//   /usr/sbin/bgw-wan-mode                             （set_mode 真正切换）
'use strict';

import { readfile, writefile, stat, popen, readlink, basename } from 'fs';
import { cursor } from 'uci';

const MODE_FILE  = '/data/bgw-wan-mode';
const NET_CFG    = '/etc/config/network';
const PSP_FILE   = '/data/scratchpad';
const MODES      = [ 'gbe', 'lan-ae', 'wan-ae', 'pon',
                     'lan-ae25', 'wan-ae25', 'lan-ae10', 'wan-ae10' ];
const WAN_PROTOS = [ 'static', 'dhcp', 'none' ];
const TOOL_DIRS  = [ '/usr/lib/bgw/ae-tools', '/data/ae-tools' ];
const ID_SFP = 0x03;  // SFF-8472 identifier: SFP/SFP+

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */

function errstr(e) {
	if (type(e) == 'object' && e != null && e.message != null)
		return '' + e.message;
	return '' + e;
}

function sh_quote(s) {
	return `'${replace(s, "'", "'\\''")}'`;
}

// 运行外部命令，始终返回 { code, out }，不抛异常。
function run(cmd) {
	try {
		let fd = popen(cmd);
		if (!fd)
			return { code: -1, out: '' };
		let out = fd.read('all');
		let code = fd.close();
		return { code: (code == null ? -1 : code),
		         out: (out == null ? '' : out) };
	} catch (e) {
		return { code: -1, out: '', error: errstr(e) };
	}
}

// 在 rootfs 工具目录里找工具，找不到返回 null。
function tool(name) {
	for (let d in TOOL_DIRS) {
		let p = d + '/' + name;
		try {
			if (stat(p) != null)
				return p;
		} catch (e) { }
	}
	return null;
}

function read_trim(path) {
	try {
		let v = readfile(path);
		return (v == null) ? null : trim(v);
	} catch (e) {
		return null;
	}
}

function read_int(path) {
	let v = read_trim(path);
	if (v == null || length(v) == 0)
		return null;
	let n = +v;
	return (type(n) == 'int' || type(n) == 'double') ? n : null;
}

function link_base(path) {
	try {
		let t = readlink(path);
		if (t == null || length(t) == 0)
			return null;
		return basename(t);
	} catch (e) {
		return null;
	}
}

function hex2(b) {
	return (b == null) ? null : sprintf('0x%02x', b & 0xff);
}

function hexbytes(arr) {
	if (arr == null)
		return null;
	let out = [];
	for (let b in arr)
		push(out, sprintf('%02x', b & 0xff));
	return join(' ', out);
}

function new_page() {
	let p = [];
	for (let i = 0; i < 256; i++)
		push(p, null);
	return p;
}

function bytes_ascii(page, from, len) {
	if (page == null || length(page) < from + len)
		return null;
	let s = '';
	for (let i = from; i < from + len; i++) {
		let b = page[i];
		if (b == null)
			return null;
		if (b == 0)
			break;
		s += chr(b);
	}
	s = trim(s);
	return (length(s) == 0) ? null : s;
}

function valid_ipv4(s) {
	if (s == null || match(s, /^[0-9]{1,3}(\.[0-9]{1,3}){3}$/) == null)
		return false;
	for (let p in split(s, '.'))
		if (int(p) > 255)
			return false;
	return true;
}

/* ------------------------------------------------------------------ */
/* i2cscan / sfpprobe 输出解析                                          */
/* ------------------------------------------------------------------ */

// i2cscan <bus> 0x50 0x50 输出形如：
//   0x50: 03 04 21 ...  | type=0x03
function parse_i2cscan(out) {
	let m = match(out, /0x50:[ \t]*([0-9a-fA-F]{2}([ \t]+[0-9a-fA-F]{2})*)/);
	if (m == null)
		return null;
	let arr = [];
	for (let tok in split(trim(m[1]), /[ \t]+/))
		if (length(tok) == 2)
			push(arr, int(tok, 16));
	return (length(arr) == 0) ? null : arr;
}

// sfpprobe <bus> 0x50 32 <off> 输出形如：
//   28: 58 50 2d ... \n  38: ...
// 返回 256 字节页数组（只会填 [base, base+31]）。
function parse_sfpprobe_page(out, base) {
	let bytes = [];
	for (let line in split(out, '\n')) {
		let m = match(line, /^[ \t]+[0-9a-fA-F]{2}:[ \t]+([0-9a-fA-F ]+)$/);
		if (m == null)
			continue;
		for (let tok in split(trim(m[1]), /[ \t]+/))
			if (length(tok) == 2)
				push(bytes, int(tok, 16));
	}
	if (length(bytes) == 0)
		return null;
	let page = new_page();
	for (let i = 0; i < length(bytes); i++)
		if (base + i < 256)
			page[base + i] = bytes[i];
	return page;
}

/* ------------------------------------------------------------------ */
/* 各项状态                                                            */
/* ------------------------------------------------------------------ */

// 扫 bus1 → bus0，返回结构化模块信息（含 EEPROM 解析）。
// raw/identifier/encoding/rate 遵循本 App 既定契约：
//   identifier = byte0，encoding = byte2，rate = byte1；
// 同时也给出标准 SFF-8472 字段：encoding_sff(byte11)、
//   bitrate_code(byte12)、bitrate_mbps(byte12*100)。
function scan_module() {
	let buses = [];
	let found = null;

	for (let bus in [ 1, 0 ]) {
		let entry = { bus: bus, present: false, raw: null };
		let ic = tool('i2cscan');
		if (ic != null) {
			let r = run(`${ic} ${bus} 0x50 0x50 2>&1`);
			let bytes = parse_i2cscan(r.out);
			if (bytes != null) {
				entry.present = true;
				entry.raw = hexbytes(bytes);
				if (found == null)
					found = { bus: bus, bytes: bytes };
			}
		}
		push(buses, entry);
	}

	let mod = {
		present: (found != null),
		bus: (found != null) ? found.bus : null,
		addr: '0x50',
		raw: (found != null) ? hexbytes(found.bytes) : null,
		identifier: null, identifier_name: null,
		encoding: null, rate: null,
		connector: null, encoding_sff: null,
		bitrate_code: null, bitrate_mbps: null,
		vendor: null, pn: null, sn: null, date: null,
		buses: buses
	};

	if (found == null)
		return mod;

	let page = new_page();
	for (let i = 0; i < length(found.bytes); i++)
		page[i] = found.bytes[i];

	// sfpprobe 只存在于 /data/ae-tools，是可选的“读后续页”增强；
	// 缺失时仍用 i2cscan 的前 32 字节（vendor 在 20..35，可读）。
	let sp = tool('sfpprobe');
	if (sp != null) {
		for (let off in [ 32, 64, 96 ]) {
			let r = run(`${sp} ${found.bus} 0x50 32 ${off} 2>&1`);
			let chunk = parse_sfpprobe_page(r.out, off);
			if (chunk != null)
				for (let i = off; i < off + 32; i++)
					if (chunk[i] != null)
						page[i] = chunk[i];
		}
	}

	let id = page[0];
	mod.identifier = hex2(id);
	mod.identifier_name = (id == ID_SFP) ? 'SFP/SFP+' : null;
	mod.encoding = hex2(page[2]);
	mod.rate = hex2(page[1]);
	mod.connector = hex2(page[1]);
	mod.encoding_sff = hex2(page[11]);
	mod.bitrate_code = hex2(page[12]);
	mod.bitrate_mbps = (page[12] != null) ? page[12] * 100 : null;
	mod.vendor = bytes_ascii(page, 20, 16);
	mod.pn = bytes_ascii(page, 40, 16);
	mod.sn = bytes_ascii(page, 68, 16);
	mod.date = bytes_ascii(page, 84, 8);

	return mod;
}

// v20 (2026-12-03): SFP 口的系统内名字从 eth5 改成 sfp0（S19bgw-ae 在 aeport
// 建出 eth5 后立刻 ip link rename）。这里以 sfp0 为准，eth5 只作为旧板/回滚
// 状态的兼容回退；两个 sysfs 目录都不存在才算“不在位”。
function get_sfp() {
	let box = {
		ifname: null, present: false, carrier: null, speed: null,
		operstate: null, mtu: null, master: null,
		rx_bytes: null, tx_bytes: null, rx_errors: null, tx_errors: null,
		rx_packets: null, tx_packets: null
	};

	let base = null;
	for (let n in [ 'sfp0', 'eth5' ]) {
		try {
			if (stat('/sys/class/net/' + n) != null) { base = n; break; }
		} catch (e) { }
	}
	if (base == null)
		return box;

	box.present = true;
	box.ifname    = base;
	box.carrier   = read_trim('/sys/class/net/' + base + '/carrier');
	box.speed     = read_trim('/sys/class/net/' + base + '/speed');
	box.operstate = read_trim('/sys/class/net/' + base + '/operstate');
	box.mtu       = read_trim('/sys/class/net/' + base + '/mtu');
	box.master    = link_base('/sys/class/net/' + base + '/master');

	for (let k in [ 'rx_bytes', 'tx_bytes', 'rx_errors', 'tx_errors',
	                'rx_packets', 'tx_packets' ])
		box[k] = read_int('/sys/class/net/' + base + '/statistics/' + k);

	return box;
}

function get_lif() {
	let box = {
		SERDES_STATUS: null, INT_STATUS: null, aligncsqq: null,
		TX_PKT_CNT: null, RX_AGG_GOOD_FRM: null,
		RX_AGG_GOOD_BYTE: null, RX_AGG_ERR_FRM: null
	};

	let lt = tool('lifstat');
	if (lt == null)
		return box;

	let out = run(`${lt} 2>&1`).out;
	let m;

	m = match(out, /SERDES\+0x0000[ \t]+STATUS[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.SERDES_STATUS = m[1];

	m = match(out, /LIF[ \t]+\+0x0014[ \t]+INT_STATUS[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.INT_STATUS = m[1];

	m = match(out, /debug_pon_sm\.aligncsqq[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.aligncsqq = m[1];

	m = match(out, /LIF[ \t]+\+0x0148[ \t]+TX_PKT_CNT[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.TX_PKT_CNT = m[1];

	m = match(out, /LIF[ \t]+\+0x0104[ \t]+RX_AGG_GOOD_FRM[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.RX_AGG_GOOD_FRM = m[1];

	m = match(out, /LIF[ \t]+\+0x0108[ \t]+RX_AGG_GOOD_BYTE[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.RX_AGG_GOOD_BYTE = m[1];

	m = match(out, /LIF[ \t]+\+0x0144[ \t]+RX_AGG_ERR_FRM[ \t]+=[ \t]+(0x[0-9a-fA-F]+)/);
	if (m != null) box.RX_AGG_ERR_FRM = m[1];

	return box;
}

function get_psp() {
	let box = { RdpaWanType: null, WanOEMac: null, WanRate: null };
	let pt = tool('psptool');
	if (pt == null)
		return box;

	for (let k in [ 'RdpaWanType', 'WanOEMac', 'WanRate' ]) {
		let r = run(`${pt} get ${PSP_FILE} ${k} 2>&1`);
		let v = trim(r.out);
		if (r.code == 0 && length(v) > 0)
			box[k] = v;
	}
	return box;
}

function get_mods() {
	let mods = { bcmepon: false, pmd: false, rdpa_mw: false };
	let text = read_trim('/proc/modules');
	if (text == null)
		return mods;

	for (let line in split(text, '\n')) {
		let sp = index(line, ' ');
		let name = (sp > 0) ? substr(line, 0, sp) : line;
		if (name == 'bcmepon' || name == 'pmd' || name == 'rdpa_mw')
			mods[name] = true;
	}
	return mods;
}

function get_wan() {
	let box = { proto: null, ipaddr: null, netmask: null, gateway: null };
	try {
		let c = cursor();
		box.proto   = c.get('network', 'wan', 'proto');
		box.ipaddr  = c.get('network', 'wan', 'ipaddr');
		box.netmask = c.get('network', 'wan', 'netmask');
		box.gateway = c.get('network', 'wan', 'gateway');
	} catch (e) { }
	return box;
}

function get_uptime() {
	let raw = read_trim('/proc/uptime');
	if (raw == null)
		return null;
	let p = split(raw, ' ');
	return (length(p) > 0) ? +p[0] : null;
}

/* ------------------------------------------------------------------ */
/* ubus 方法                                                           */
/* ------------------------------------------------------------------ */

return {
	'luci.bgw-sfp': {
		// 一次返回前端需要的全部状态
		status: {
			call: function(req) {
				try {
					let sfp = get_sfp();
					return {
mode: (read_trim(MODE_FILE) ?? "") || "gbe",
						modes: MODES,
						sfp0: sfp,
						// 兼容旧 overview.js（浏览器缓存的旧页面按 eth5 取名）
						eth5: sfp,
						module: scan_module(),
						lif: get_lif(),
						psp: get_psp(),
						mods: get_mods(),
						wan: get_wan(),
						uptime: get_uptime()
					};
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		// 手动重新扫描两个 i2c bus（先 bus1 再 bus0）
		scan: {
			call: function(req) {
				try {
					return scan_module();
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		// 白名单校验 → 写模式文件 → 后台调用 bgw-wan-mode → 立即返回
		// （脚本会 reboot；后台延迟 1s 是为了让本次 ubus 回复先送达）
		set_mode: {
			args: { mode: 'string' },
			call: function(req) {
				try {
					let mode = req.args ? req.args.mode : null;
					if (mode == null || length(mode) == 0)
						return { error: 'missing mode' };
					if (index(MODES, mode) < 0)
						return { error: 'invalid mode: ' + mode };

					let wr;
					try {
						wr = writefile(MODE_FILE, mode + '\n');
					} catch (e) {
						return { error: 'write ' + MODE_FILE + ' failed: ' + errstr(e) };
					}
					if (wr == null)
						return { error: 'write ' + MODE_FILE + ' failed' };

					run('sync');
					run(`( sleep 1; /usr/sbin/bgw-wan-mode ${sh_quote(mode)} ) >/tmp/bgw-sfp-setmode.log 2>&1 &`);

					return { ok: true, reboot: true, mode: mode };
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		// 打包诊断到 /tmp/bgw-sfp-diag-<ts>.txt
		diag: {
			call: function(req) {
				try {
					let ts = time();
					let path = `/tmp/bgw-sfp-diag-${ts}.txt`;
					let out = [];

					push(out, '# BGW320-505 SFP+/AE diagnostic');
					push(out, '# generated: ' + ts);
					push(out, '# mode: ' + (read_trim(MODE_FILE) ?? ''));
					push(out, '');

					let lt = tool('lifstat');
					push(out, '## lifstat (' + (lt ?? 'missing') + ')');
					push(out, lt ? run(lt + ' 2>&1').out : '(lifstat not found)');
					push(out, '');

					let ic = tool('i2cscan');
					for (let bus in [ 1, 0 ]) {
						push(out, '## i2cscan bus ' + bus + ' (0x50)');
						push(out, ic ? run(`${ic} ${bus} 0x50 0x50 2>&1`).out
						             : '(i2cscan not found)');
						push(out, '');
					}

					push(out, '## psptool get ' + PSP_FILE);
					let pt = tool('psptool');
					for (let k in [ 'RdpaWanType', 'WanOEMac', 'WanRate' ])
						push(out, k + '=' + (pt ? trim(run(`${pt} get ${PSP_FILE} ${k} 2>&1`).out) : '?'));
					push(out, '');

					push(out, '## dmesg (last 200 matching lines)');
					push(out, run("dmesg | grep -iE 'ae|sfp|trx|optical|lif|serdes' | tail -n 200 2>&1").out);
					push(out, '');

					let sfp = get_sfp();
					push(out, '## sysfs sfp0 (ifname=' + (sfp.ifname ?? 'none') + ')');
					for (let f in [ 'carrier', 'speed', 'operstate', 'mtu' ])
						push(out, f + '=' + (read_trim('/sys/class/net/' + (sfp.ifname ?? 'sfp0') + '/' + f) ?? '?'));
					push(out, '');

					let text = join('\n', out) + '\n';
					let wr;
					try {
						wr = writefile(path, text);
					} catch (e) {
						return { error: 'write ' + path + ' failed: ' + errstr(e) };
					}
					if (wr == null)
						return { error: 'write ' + path + ' failed' };

					let size = null;
					try {
						let st = stat(path);
						size = st ? st.size : null;
					} catch (e) { }

					return { ok: true, path: path, size: size };
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		wan_get: {
			call: function(req) {
				try {
					return get_wan();
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		wan_set: {
			args: { proto: 'string', ipaddr: 'string',
			        netmask: 'string', gateway: 'string' },
			call: function(req) {
				try {
					let a = req.args ?? {};
					let proto = a.proto;

					if (proto == null || index(WAN_PROTOS, proto) < 0)
						return { error: 'invalid proto: ' + (proto ?? '') };

					if (proto == 'static') {
						if (!valid_ipv4(a.ipaddr))
							return { error: 'invalid ipaddr' };
						if (!valid_ipv4(a.netmask))
							return { error: 'invalid netmask' };
						if (a.gateway != null && length(a.gateway) > 0 &&
						    !valid_ipv4(a.gateway))
							return { error: 'invalid gateway' };
					}

					let c = cursor();
					c.set('network', 'wan', 'proto', proto);
					if (proto == 'static') {
						c.set('network', 'wan', 'ipaddr', a.ipaddr);
						c.set('network', 'wan', 'netmask', a.netmask);
						c.set('network', 'wan', 'gateway', a.gateway ?? '');
					}
					c.commit('network');

					let r = run('ubus call network reload 2>&1');
					return { ok: true, proto: proto,
					         reload_rc: r.code, reload: trim(r.out) };
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		}
	}
};
