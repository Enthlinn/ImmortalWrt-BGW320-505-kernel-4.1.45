#!/usr/bin/ucode
// SPDX-License-Identifier: Apache-2.0
// luci-app-bgw-netmode —— BGW320-505 网络模式向导后端
//
// 注册 ubus 对象 bgw.netmode，方法：
//   status → { mode: 1|2|3, wan: "<netdev>"|"", lan_ports: [...],
//              lan_proto: "static"|"dhcp", dhcp_server: bool,
//              wan_proto, wan6_proto, recorded, detected, boot_auto }
//   apply  → { ok: bool, rc: int, output: "<最后 40 行>" }
//
// 只做参数白名单校验、调用 /usr/sbin/bgw-netmode、解析 key=value 输出；
// 真正的 uci 读写 / 备份 / 服务重载全部在 CLI 脚本里完成（单一事实源）。
// 所有方法都自行 try/catch，失败一律返回带 error 的对象，绝不让异常穿透到 ubus。
'use strict';

import { popen } from 'fs';

const CLI = '/usr/sbin/bgw-netmode';
const TAIL_LINES = 40;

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

// 运行外部命令，始终返回 { code, out }，不抛异常（同 bgw-sfp.uc）。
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

// 只接受 "1" / "2" / "3"（req.args.mode 声明为 string，这里同时兼容数字）。
function valid_mode(v) {
	if (v == null)
		return null;
	let s = '' + v;
	return (s == '1' || s == '2' || s == '3') ? s : null;
}

// 只接受十进制整数串（CLI status 里 recorded 可能是 "none"，不能直接 +v）。
function to_int(v, def) {
	if (v == null)
		return def;
	let s = '' + v;
	if (match(s, /^-?[0-9]+$/) == null)
		return def;
	return int(s);
}

// 解析 CLI `status` 的 key=value 行；值保留内部空格（如 lan_ports）。
function parse_kv(text) {
	let out = {};
	let lines = split(text ?? '', '\n');
	for (let line in lines) {
		let i = index(line, '=');
		if (i <= 0)
			continue;
		let k = trim(substr(line, 0, i));
		let v = substr(line, i + 1);
		if (length(v) > 0 && substr(v, length(v) - 1, 1) == '\r')
			v = substr(v, 0, length(v) - 1);
		v = trim(v);
		if (length(k) > 0)
			out[k] = v;
	}
	return out;
}

// 取最后 max 行（跳过末尾空行）。
function tail_lines(text, max) {
	let lines = split(text ?? '', '\n');
	let end = length(lines);
	let last;
	while (end > 0) {
		last = lines[end - 1];
		if (length(last) == 0 || trim(last) == '')
			end--;
		else
			break;
	}
	let start = end - max;
	if (start < 0)
		start = 0;
	let out = [];
	for (let i = start; i < end; i++)
		push(out, lines[i]);
	return join('\n', out);
}

/* ------------------------------------------------------------------ */
/* status / apply                                                      */
/* ------------------------------------------------------------------ */

function get_status() {
	let r = run(`${CLI} status 2>&1`);
	if (r.code != 0)
		return { error: 'bgw-netmode status failed (rc=' + r.code + '): ' + trim(r.out) };

	let kv = parse_kv(r.out);
	let mode = to_int(kv.mode, null);
	if (mode == null || mode < 1 || mode > 3)
		return { error: 'unexpected bgw-netmode status output: ' + trim(r.out) };

	let ports = [];
	let raw_ports = trim(kv.lan_ports ?? '');
	if (length(raw_ports) > 0) {
		let parts = split(raw_ports, /[ \t]+/);
		for (let p in parts)
			if (length(p) > 0)
				push(ports, p);
	}

	return {
		mode: mode,
		wan: kv.wan ?? '',
		lan_ports: ports,
		lan_proto: (length(kv.lan_proto ?? '') > 0) ? kv.lan_proto : 'none',
		dhcp_server: (kv.dhcp_server == 'true'),
		wan_proto: (length(kv.wan_proto ?? '') > 0) ? kv.wan_proto : 'none',
		wan6_proto: (length(kv.wan6_proto ?? '') > 0) ? kv.wan6_proto : 'none',
		recorded: to_int(kv.recorded, 0),
		detected: to_int(kv.detected, 0),
		boot_auto: (kv.boot_auto == 'armed')
	};
}

function apply_mode(mode) {
	let r = run(`${CLI} ${sh_quote(mode)} 2>&1`);
	return {
		ok: (r.code == 0),
		rc: (r.code == null ? -1 : r.code),
		output: tail_lines(r.out, TAIL_LINES)
	};
}

/* ------------------------------------------------------------------ */
/* ubus 方法表                                                         */
/* ------------------------------------------------------------------ */

return {
	'bgw.netmode': {
		// 当前模式与关键 uci 值（供 LuCI 卡片高亮与轮询）
		status: {
			call: function(req) {
				try {
					return get_status();
				} catch (e) {
					return { error: errstr(e) };
				}
			}
		},

		// 白名单校验 → 同步调用 bgw-netmode <mode> → 返回 ok/rc/output
		apply: {
			args: { mode: 'string' },
			call: function(req) {
				try {
					let a = req.args ?? {};
					let m = valid_mode(a.mode);
					if (m == null) {
						let bad = (a.mode == null) ? '' : ('' + a.mode);
						return { ok: false, rc: 2,
						         output: 'invalid mode: ' + bad };
					}
					return apply_mode(m);
				} catch (e) {
					return { ok: false, rc: -1, output: '',
					         error: errstr(e) };
				}
			}
		}
	}
};
