#!/usr/bin/ucode
// SPDX-License-Identifier: Apache-2.0
// luci-app-bgw-slot —— BGW320-505 当前启动槽位信息（供 status/overview 展示）
//
// 注册 ubus 对象 luci.bgw-slot，方法 status：
//   { slot, rootfs_dev, bootfs_dev, root_dev, boot_id,
//     seq_slot1, seq_slot2, last_commit, kernel }
'use strict';

import { readfile, popen } from 'fs';

function read_trim(path) {
	try {
		let v = readfile(path);
		return v ? trim(v) : '';
	} catch (e) { return ''; }
}

function run(cmd) {
	try {
		let fd = popen(cmd);
		if (!fd)
			return '';
		let out = fd.read('all');
		fd.close();
		return out ? trim(out) : '';
	} catch (e) { return ''; }
}

function parse_root(cmdline) {
	let parts = split(cmdline, ' ');
	for (let i = 0; i < length(parts); i++) {
		let p = parts[i];
		if (length(p) > 5 && substr(p, 0, 5) == 'root=')
			return substr(p, 5);
	}
	return '';
}

function slot_from_root(root) {
	if (root == '/dev/mmcblk0p3')
		return { slot: 1, rootfs_dev: '/dev/mmcblk0p3', bootfs_dev: '/dev/mmcblk0p2' };
	if (root == '/dev/mmcblk0p7')
		return { slot: 2, rootfs_dev: '/dev/mmcblk0p7', bootfs_dev: '/dev/mmcblk0p6' };
	return { slot: 0, rootfs_dev: root, bootfs_dev: '' };
}

function last_line(path) {
	let v = read_trim(path);
	if (!length(v))
		return '';
	let lines = split(v, '\n');
	for (let i = length(lines) - 1; i >= 0; i--) {
		let l = trim(lines[i]);
		if (length(l))
			return l;
	}
	return '';
}

function mdata_seqs() {
	let out = run('. /lib/upgrade/mdata-bump.sh 2>/dev/null; ' +
		'echo "$(bgw_mdata_seq_of /dev/mmcblk0p4) $(bgw_mdata_seq_of /dev/mmcblk0p8)"');
	let p = split(out, ' ');
	return { s1: (length(p) > 0) ? p[0] : '', s2: (length(p) > 1) ? p[1] : '' };
}

return {
	'luci.bgw-slot': {
		status: {
			call: function(req) {
				try {
					let cmdline = read_trim('/proc/cmdline');
					let root = parse_root(cmdline);
					let info = slot_from_root(root);
					let seq = mdata_seqs();
					return {
						slot: info.slot,
						rootfs_dev: info.rootfs_dev,
						bootfs_dev: info.bootfs_dev,
						root_dev: root,
						boot_id: read_trim('/data/boot.id'),
						seq_slot1: seq.s1,
						seq_slot2: seq.s2,
						last_commit: last_line('/data/bgw-commit.state'),
						kernel: read_trim('/proc/version')
					};
				} catch (e) {
					return { error: (type(e) == 'object' && e != null && e.message != null) ? ('' + e.message) : ('' + e) };
				}
			}
		}
	}
};
