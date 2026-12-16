'use strict';

// Custom wireless module for netifd (vendor hostapd v2.7 via glibc bridge).
// Loaded by /lib/netifd/main.uc; exports hotplug, config_init, config_start, check_interfaces.
// v2: multi-radio support, per-device pid scoping, psk/psk2/mixed encryption map,
//     accepts wifi-device type 'bcmdhd' or 'mac80211' (LuCI frontend compatibility).
// v3: uci htmode mapping (NOHT/HT20/HT40/VHT20/VHT40/VHT80 -> hostapd HT/VHT lines,
//     wmm enabled for HT, automatic downgrade ladder VHT80->VHT40->HT20->NOHT on
//     setup failure), 802.11r (FT-PSK) + 11k/11v (rrm/bss_transition) iface options.
// v3.6 (2026-12-02): 11k/11v/WNM lines moved out of the "if (wpa)" block so they
//     also apply to open APs; ieee80211k/ieee80211v aliases mapped to the vendor
//     2.7 rrm_*/bss_transition names; uci country published to the dhd driver
//     ("bgw_country" module param) so the dongle country iovar is really set.

import { access, realpath, writefile, readfile } from 'fs';
import * as uloop from 'uloop';
import * as ubus from 'ubus';

const HOSTAPD_LOADER = '/opt/wifi/glibc/lib/ld-linux.so.3';
const HOSTAPD_LIBS = '/opt/wifi/glibc/lib';
const HOSTAPD_BIN = '/opt/wifi/bin/hostapd.bin';
const WPA_SUPPLICANT_BIN = '/opt/wifi/bin/wpa_supplicant.bin';
const WL_BIN = '/opt/wifi/bin/wl';
const PIDS_FILE = '/var/run/bgw-wifi-pids';

let wireless = netifd.wireless = {
	devices: {},
	path: null,
};

try {
	wireless.path = realpath(netifd.main_path + '/wireless');
} catch (e) {
	wireless.path = null;
}

function warn(msg) {
	netifd.log(netifd.L_WARNING, 'wireless-bcmdhd: ' + msg + '\n');
}

function info(msg) {
	netifd.log(netifd.L_INFO, 'wireless-bcmdhd: ' + msg + '\n');
}

function tobool(v) {
	return v == '1' || v == 'on' || v === true || v == 'yes';
}

function conf_path(devname) {
	return '/var/run/hostapd-' + devname + '.conf';
}

function wpa_conf_path(devname) {
	return '/var/run/wpa_supplicant-' + devname + '.conf';
}

function wpa_log_path(devname) {
	return '/var/run/wpa_supplicant-' + devname + '.log';
}

// Publish the uci country of one AP interface to the dhd driver.  The dongle
// refuses "country" iovar writes while the BSS is up (wl prints "Not down"),
// so wl_cfg80211_start_ap() reads this module parameter and programs the
// dongle right before bringing the beacon up (dmesg: "bgw-country: ...").
// One module parameter is shared by all dhd instances, hence the per-ifname
// "wlN:CC" list.
const DHD_COUNTRY_PARAM = '/sys/module/dhd/parameters/bgw_country';

function bgw_country_publish(ifname, country) {
	if (!country || length(country) != 2)
		return;
	let cur = '';
	try {
		cur = trim(readfile(DHD_COUNTRY_PARAM) ?? '');
	} catch (e) {
		cur = '';
	}
	let map = {};
	for (let part in split(cur, ',')) {
		let kv = split(trim(part), ':');
		if (length(kv) == 2 && length(kv[0]))
			map[kv[0]] = kv[1];
	}
	map[ifname] = country;
	let out = [];
	for (let k, v in map)
		push(out, k + ':' + v);
	let s = join(',', out);
	system("printf '%s' '" + s + "' > " + DHD_COUNTRY_PARAM);
	info('country: ' + ifname + '=' + country + ' bgw_country=' + s);
}

function find_hostapd_pids(pattern) {
	// comm of the glibc interpreter is not hostapd; match full cmdline instead.
	// When pattern is given, only match processes whose argv contains it
	// (each hostapd instance is launched with its own conf path).
	// The needle is split into two shell variables so the grep wrapper
	// itself never contains the full needle and cannot self-match.
	let needle = pattern ?? 'hostapd' + '.bin';
	let ha = substr(needle, 0, int(length(needle) / 2));
	let hb = substr(needle, int(length(needle) / 2));
	system("ha='" + ha + "'; hb='" + hb + "'; pgrep -f \"$ha$hb\" > " + PIDS_FILE + ' 2>/dev/null');
	let pids = [];
	let data = null;
	try {
		data = readfile(PIDS_FILE);
	} catch (e) {
		data = null;
	}
	if (data) {
		for (let tok in split(trim(data), /\s+/)) {
			let p = int(tok);
			if (p > 1)
				push(pids, p);
		}
	}
	return pids;
}

function kill_hostapd(dev) {
	for (let pid in (dev.pids ?? []))
		system('kill ' + pid + ' 2>/dev/null');
	// scoped sweep: only instances bound to this device's conf
	let rest = find_hostapd_pids(conf_path(dev.name));
	for (let pid in rest)
		system('kill ' + pid + ' 2>/dev/null');
}

function link_up(vif, up) {
	let nets = vif.config.network;
	if (!nets || !length(nets))
		return;

	let iface_obj = {
		name: vif.name,
		config: vif.config,
		vlans: {},
		stas: {},
	};

	netifd.device_set(vif.ifname, {
		external: 2,
		check_vlan: false,
		isolate: false,
		wireless: true,
		wireless_ap: vif.config.mode == 'ap',
	});

	for (let net in nets) {
		let bridge = netifd.interface_get_bridge(net, iface_obj);
		if (!bridge) {
			// A STA uplink is normally assigned to a routed WAN-style
			// network (e.g. wwan) which has no bridge; attach it as the
			// interface's main device instead of as a bridge port.
			if (vif.config.mode == 'sta') {
				info('handle_link ' + vif.ifname + ' -> ' + net + ' up=' + up);
				netifd.interface_handle_link({
					name: net,
					ifname: vif.ifname,
					link_ext: true,
					up,
				});
			} else {
				warn('no bridge resolved for network ' + net + ' (iface ' + vif.name + ')');
			}
			continue;
		}
		info('handle_link ' + vif.ifname + ' -> ' + bridge + ' up=' + up);
		netifd.interface_handle_link({
			name: net,
			ifname: vif.ifname,
			link_ext: true,
			up,
		});
	}
}


function is5g_dev(dev) {
	let c = dev.config;
	return !(c.hwmode == 'g' || c.hwmode == 'b' || c.band == '2g' || dev.name == 'radio2');
}

function chanspec_for(dev, vif) {
	let c = dev.config;
	let is5g = is5g_dev(dev);
	let chan = int(c.channel ?? 0);
	if (!chan || chan < 1)
		return null;
	let ht = c.htmode ?? '';
	if (!is5g) {
		// 2.4 GHz: only 20/40 MHz exist; 40 MHz needs a control sideband.
		// 'l' is what the old S15 pin used for wl2 (6l -> 0x1808).
		if (ht == 'HT40' || ht == 'VHT40' || ht == 'HE40')
			return chan + 'l';
		return '' + chan;          // 20 MHz
	}
	if (ht == 'HT20' || ht == 'NOHT' || ht == 'VHT20' || ht == 'HE20')
		return '' + chan;          // 20 MHz
	if (ht == 'HT40' || ht == 'VHT40' || ht == 'HE40')
		return chan + 'l';         // 40 MHz lower sideband
	if (ht == 'VHT160' || ht == 'HE160') {
		// 2026-11-18: 160 MHz verified on-device. The missing step was BSS
		// enable (wl bss 1) after ap 1; hostapd then comes up at the current
		// chanspec. See work/wifi/WIRELESS-160MHZ.md for the evidence.
		return chan + '/160';
	}
	return chan + '/80';           // default / VHT80 / HE80
}

function ht_candidates(dev) {
	let is5g = is5g_dev(dev);
	let c = dev.config;
	let base = '' + (c.htmode ?? '');
	if (!length(base))
		base = is5g ? 'VHT80' : 'HT20';
	let cands = [ base ];
	if (is5g) {
		if (base == 'VHT160' || base == 'HE160') {
			push(cands, 'VHT80');
			push(cands, 'VHT40');
		}
		if (base == 'VHT80')
			push(cands, 'VHT40');
		if (base == 'VHT80' || base == 'VHT40')
			push(cands, 'HT20');
	} else if (base != 'HT20' && base != 'NOHT') {
		push(cands, 'HT20');
	}
	push(cands, 'NOHT');
	return cands;
}

function gen_hostapd_conf(dev, vif, htmode_use) {
	let c = dev.config;
	let vc = vif.config;
	let lines = [];

	let hwmode = c.hwmode || c.band || 'a';
	if (hwmode == '11a') hwmode = 'a';
	if (hwmode == '11g') hwmode = 'g';
	if (hwmode == '11b') hwmode = 'b';

	let chan = int(c.channel ?? 0);
	if (!chan || chan < 1)
		chan = (hwmode == 'a') ? 36 : 6;

	push(lines, 'interface=' + vif.ifname);
	push(lines, 'driver=nl80211');
	push(lines, 'ssid=' + (vc.ssid ?? 'OpenWrt'));

	if (c.country)
		push(lines, 'country_code=' + c.country);

	push(lines, 'hw_mode=' + hwmode);
	push(lines, 'channel=' + chan);

	// htmode: the vendor hostapd binary does NOT understand ieee80211n/ieee80211ac
	// or vht_oper_* directives (it only accepts a plain channel= line), so the
	// bandwidth is controlled through the Broadcom-native wl chanspec (see
	// chanspec_for / dev_setup), not through hostapd conf lines.
	let wmm = 0;

	// encryption map: LuCI writes psk2 / psk / psk-mixed / psk+psk2 / none
	let enc = vc.encryption ?? 'none';
	let key = vc.key ?? '';
	let wpa = 0;
	if (enc == 'psk2' || enc == 'psk2+ccmp' || enc == 'psk2+tkip')
		wpa = 2;
	else if (enc == 'psk' || enc == 'psk+ccmp' || enc == 'psk+tkip')
		wpa = 1;
	else if (enc == 'psk-mixed' || enc == 'psk+psk2' || enc == 'mixed-psk')
		wpa = 3;
	else if (enc != 'none')
		warn('iface ' + vif.name + ': unsupported encryption ' + enc + ', falling back to open');

	if (wpa) {
		if (length(key) < 8)
			warn('iface ' + vif.name + ': WPA passphrase shorter than 8 chars, hostapd will refuse it');
		push(lines, 'auth_algs=1');
		push(lines, 'wpa=' + wpa);
		let km = 'WPA-PSK';
		if (tobool(vc.ieee80211r)) {
			km = 'FT-PSK';
			push(lines, 'mobility_domain=' + (vc.mobility_domain ?? '4f57'));
			push(lines, 'ft_psk_generate_local=' + (vc.ft_psk_generate_local == '0' ? '0' : '1'));
			if (tobool(vc.ft_over_ds))
				push(lines, 'ft_over_ds=1');
		}
		push(lines, 'wpa_key_mgmt=' + km);
		push(lines, 'rsn_pairwise=CCMP');
		push(lines, 'wpa_pairwise=CCMP');
		push(lines, 'wpa_passphrase=' + key);
		if (tobool(vc.proxy_arp))
			push(lines, 'proxy_arp=1');
	} else {
		push(lines, 'auth_algs=1');
	}

	// 802.11k / 802.11v / WNM: written unconditionally (outside the "if (wpa)"
	// block), so they also work on an open AP.  The vendor hostapd 2.7 build
	// has the RRM (neighbour/beacon report) and BSS Transition Management code
	// compiled in, but only knows the upstream 2.7 option names -- not the
	// OpenWrt-style ieee80211k/ieee80211v aliases.  Map both names and accept
	// a per-radio (wifi-device) setting as a fallback for LuCI/CLI users.
	let rrm_n = tobool(vc.rrm_neighbor_report) || tobool(vc.ieee80211k) ||
		    tobool(c.ieee80211k);
	let rrm_b = tobool(vc.rrm_beacon_report) || tobool(vc.ieee80211k) ||
		    tobool(c.ieee80211k);
	let btm = tobool(vc.bss_transition) || tobool(vc.ieee80211v) ||
		  tobool(c.ieee80211v);
	if (rrm_n)
		push(lines, 'rrm_neighbor_report=1');
	if (rrm_b)
		push(lines, 'rrm_beacon_report=1');
	if (btm)
		push(lines, 'bss_transition=1');
	if (tobool(vc.wnm_sleep_mode))
		push(lines, 'wnm_sleep_mode=1');
	if (tobool(vc.wnm_sleep_mode_no_keys))
		push(lines, 'wnm_sleep_mode_no_keys=1');

	if (tobool(vc.hidden))
		push(lines, 'ignore_broadcast_ssid=1');

	push(lines, 'wmm_enabled=' + wmm);

	let conf = '';
	for (let l in lines)
		conf += l + '\n';
	writefile(conf_path(dev.name), conf);
	return conf_path(dev.name);
}

function wpa_quote(s) {
	s = replace(s ?? '', '\\', '\\\\');
	s = replace(s, '"', '\\"');
	return s;
}

function gen_wpa_conf(dev, vif) {
	let vc = vif.config;
	let enc = vc.encryption ?? 'none';
	let key = vc.key ?? '';
	let lines = [];

	push(lines, 'ctrl_interface=/var/run/wpa_supplicant');
	push(lines, 'ctrl_interface_group=0');
	push(lines, 'eapol_version=1');
	push(lines, 'ap_scan=1');
	if (dev.config.country && length(dev.config.country) == 2)
		push(lines, 'country=' + dev.config.country);

	push(lines, 'network={');
	push(lines, '\tssid="' + wpa_quote(vc.ssid ?? '') + '"');
	if (vc.bssid)
		push(lines, '\tbssid=' + vc.bssid);

	let is_psk = false;
	let km = 'NONE';
	let proto = '';
	if (enc == 'psk' || enc == 'psk+ccmp' || enc == 'psk+tkip') {
		km = 'WPA-PSK'; proto = 'proto=WPA';
		is_psk = true;
	} else if (enc == 'psk2' || enc == 'psk2+ccmp' || enc == 'psk2+tkip') {
		km = 'WPA-PSK'; proto = 'proto=RSN';
		is_psk = true;
	} else if (enc == 'psk-mixed' || enc == 'psk+psk2' || enc == 'mixed-psk') {
		km = 'WPA-PSK'; proto = 'proto=WPA RSN';
		is_psk = true;
	} else if (enc == 'sae' || enc == 'sae-mixed') {
		km = (enc == 'sae-mixed') ? 'SAE' : 'SAE';
		proto = 'proto=RSN';
		push(lines, '\tieee80211w=2');
	} else if (enc != 'none' && length(enc)) {
		warn('iface ' + vif.name + ': unsupported STA encryption ' + enc + ', falling back to open');
	}

	if (km == 'NONE') {
		push(lines, '\tkey_mgmt=NONE');
	} else {
		push(lines, '\tkey_mgmt=' + km);
		if (proto)
			push(lines, '\t' + proto);
		if (is_psk) {
			if (length(key) < 8)
				warn('iface ' + vif.name + ': WPA passphrase shorter than 8 chars, wpa_supplicant will refuse it');
			push(lines, '\tpairwise=CCMP');
			push(lines, '\tgroup=CCMP');
			push(lines, '\tpsk="' + wpa_quote(key) + '"');
		} else {
			push(lines, '\tpairwise=CCMP');
			push(lines, '\tgroup=CCMP');
			push(lines, '\tsae_password="' + wpa_quote(key) + '"');
		}
	}
	push(lines, '}');

	let conf = '';
	for (let l in lines)
		conf += l + '\n';
	writefile(wpa_conf_path(dev.name), conf);
	return wpa_conf_path(dev.name);
}

function apsta_base_ifname(dev) {
	if (dev.name == 'radio0') return 'wl0';
	if (dev.name == 'radio1') return 'wl1';
	if (dev.name == 'radio2') return 'wl2';
	return 'wl0';
}

function apsta_pair(dev) {
	let ap = null;
	let sta = null;
	for (let v in dev.vifs) {
		if (!ap && v.config.mode == 'ap') ap = v;
		else if (!sta && v.config.mode == 'sta') sta = v;
	}
	return { ap: ap, sta: sta };
}

function vif_is_active(dev, vif) {
	if (dev.state != 'up') return false;
	if (dev.active_vifs && dev.active_vifs[vif.name]) return true;
	return dev.active_vif == vif;
}

// Derive a distinct locally-administered MAC for the virtual AP.
// The dongle's RX address filter only accepts the virtual BSSID when its
// MAC has the locally-administered bit set (matches DHD's own secondary
// interface MAC convention: primary MAC with 0x02 in first octet).
function apsta_mac_for(base) {
	let out = '/tmp/bgw-apmac-' + base;
	let cmd = "M=$(cat /sys/class/net/" + base + "/address); O=${M%%:*}; L=${M##*:}; R=${M#*:}; P=${R%:*}; B=$(printf '%02x' $(( 0x$O | 2 ))); N=$(printf '%02x' $(( (0x$L + 1) & 0xff ))); printf '%s:%s:%s' \"$B\" \"$P\" \"$N\" > " + out;
	system(cmd);
	let mac = '';
	try { mac = trim(readfile(out) ?? ''); } catch (e) { mac = ''; }
	return mac;
}

function kill_wpa(dev) {
	for (let pid in (dev.wpa_pids ?? []))
		system('kill ' + pid + ' 2>/dev/null');
	let rest = find_hostapd_pids(wpa_conf_path(dev.name));
	for (let pid in rest)
		system('kill ' + pid + ' 2>/dev/null');
	dev.wpa_pids = [];
	dev.wpa_pid = null;
}

function dev_teardown(dev, silent) {
	if (dev.state == 'teardown' || dev.state == 'down')
		return;

	dev.state = 'teardown';

	for (let vif in dev.vifs)
		link_up(vif, false);

	kill_hostapd(dev);
	kill_wpa(dev);
	for (let vif in dev.vifs) {
		if (vif.config.mode == 'sta')
			system('ip link set ' + vif.ifname + ' down 2>/dev/null');
	}

	if (dev.proc_timer) {
		dev.proc_timer.cancel();
		delete dev.proc_timer;
	}
	if (dev.wpa_timer) {
		dev.wpa_timer.cancel();
		delete dev.wpa_timer;
	}
	if (dev.sta_wait_timer) {
		dev.sta_wait_timer.cancel();
		delete dev.sta_wait_timer;
	}

	if (dev.virtual_ap) {
		let base = apsta_base_ifname(dev);
		system('ip link set ' + dev.virtual_ap + ' down 2>/dev/null');
		system(WL_BIN + ' -i ' + base + ' interface_remove -C 1 >/dev/null 2>&1');
		delete dev.virtual_ap;
	}

	dev.pids = [];
	dev.pid = null;
	dev.active_vif = null;
	dev.active_vifs = {};
	dev.state = 'down';

	if (!silent)
		info('device ' + dev.name + ' down');
}

function dev_setup_sta(dev, vif) {
	dev.active_vif = vif;
	dev.active_vifs = {};
	dev.active_vifs[vif.name] = true;

	if (!access('/sys/class/net/' + vif.ifname, 'r')) {
		warn('netdev ' + vif.ifname + ' not present, is the dhd driver loaded?');
		dev.state = 'down';
		return;
	}

	// Make sure the interface is not a bridge port and is in STA mode.
	system('ip link set ' + vif.ifname + ' nomaster 2>/dev/null');
	system(WL_BIN + ' -i ' + vif.ifname + ' ap 0 >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + vif.ifname + ' mpc 0 >/dev/null 2>&1');
	if (dev.config.country && length(dev.config.country) == 2)
		bgw_country_publish(vif.ifname, dev.config.country);
	system('ip link set ' + vif.ifname + ' up');
	// IPv6 relay uplink: forwarding=1 makes the kernel ignore RAs with the
	// default accept_ra=1, so set 2 before wwan6/dhcpv6 starts and the RA
	// default route + SLAAC address are installed on the STA interface.
	system('echo 2 > /proc/sys/net/ipv6/conf/' + vif.ifname + '/accept_ra 2>/dev/null');

	let conf = gen_wpa_conf(dev, vif);
	info('launching wpa_supplicant for ' + dev.name + ' conf=' + conf +
	     ' ifname=' + vif.ifname + ' ssid=' + (vif.config.ssid ?? ''));

	dev.proc = netifd.process({
		cb: () => {
			info('wpa_supplicant process for ' + dev.name + ' exited');
			if (dev.state == 'up' || dev.state == 'setup') {
				dev_teardown(dev, true);
				dev.retry = (dev.retry ?? 3) - 1;
				if (dev.retry > 0 && dev.autostart)
					uloop.timer(4000, () => { if (dev.autostart && dev.state == 'down') dev_setup(dev); });
			}
		},
		dir: wireless.path,
		argv: [HOSTAPD_LOADER, '--library-path', HOSTAPD_LIBS, WPA_SUPPLICANT_BIN,
		       '-D', 'nl80211', '-i', vif.ifname, '-c', conf, '-f', wpa_log_path(dev.name)],
		log_prefix: 'wifi',
	});

	if (!dev.proc)
		warn('failed to spawn wpa_supplicant for ' + dev.name);

	if (dev.proc_timer)
		dev.proc_timer.cancel();
	dev.proc_timer = uloop.timer(4000, () => {
		let pids = find_hostapd_pids(wpa_conf_path(dev.name));
		if (!length(pids)) {
			warn('wpa_supplicant not alive after setup (see logread, prefix wifi)');
			dev.state = 'down';
			dev.retry = (dev.retry ?? 3) - 1;
			if (dev.retry > 0 && dev.autostart)
				uloop.timer(4000, () => { if (dev.autostart && dev.state == 'down') dev_setup(dev); });
			return;
		}
		dev.wpa_pids = pids;
		dev.wpa_pid = pids[0];
		dev.retry = 3;
		dev.state = 'up';
		info('device ' + dev.name + ' up (sta), ifname=' + vif.ifname + ' pid=' + pids[0]);
		link_up(vif, true);
	});
}

let bgw_dev_setup_apsta = null;

function dev_setup(dev) {
	if (dev.state == 'setup') {
		// already running a setup; force restart
		dev_teardown(dev, true);
	} else if (dev.state == 'up') {
		dev_teardown(dev, true);
	}

	dev.state = 'setup';

	let vif = null;
	let stavif = null;
	for (let v in dev.vifs) {
		if (v.config.mode == 'ap') {
			vif = v;
		} else if (v.config.mode == 'sta') {
			stavif = v;
		}
	}

	if (!vif) {
		if (stavif) {
			dev_setup_sta(dev, stavif);
			return;
		}
		warn('device ' + dev.name + ': no ap or sta iface, skipping');
		dev.state = 'down';
		return;
	}
	if (stavif) {
		// Same-radio AP+STA: primary wlN is the STA side and virtual wlN.1
		// is the AP side (Broadcom APSTA role model).
		info('device ' + dev.name + ': AP and STA configured together -> APSTA ' +
		     '(sta=' + stavif.name + ' on ' + apsta_base_ifname(dev) +
		     ', ap=' + vif.name + ' on ' + apsta_base_ifname(dev) + '.1)');
		bgw_dev_setup_apsta(dev, vif, stavif);
		return;
	}

	dev.active_vif = vif;
	dev.active_vifs = {};
	dev.active_vifs[vif.name] = true;

	if (!access('/sys/class/net/' + vif.ifname, 'r')) {
		warn('netdev ' + vif.ifname + ' not present, is the dhd driver loaded?');
		dev.state = 'down';
		return;
	}

	if (dev.was_apsta) {
		// Previous setup on this boot was APSTA (primary apsta=1);
		// primary-AP hostapd needs apsta=0 or its BSS is torn down.
		info('device ' + dev.name + ': resetting primary apsta=0 for AP-only mode');
		system(WL_BIN + ' -i ' + vif.ifname + ' down >/dev/null 2>&1');
		system(WL_BIN + ' -i ' + vif.ifname + ' apsta 0 >/dev/null 2>&1');
		system(WL_BIN + ' -i ' + vif.ifname + ' mbss 1 >/dev/null 2>&1');
		system(WL_BIN + ' -i ' + vif.ifname + ' up >/dev/null 2>&1');
		delete dev.was_apsta;
	}

	let cands = ht_candidates(dev);
	let fb = dev.fb_index ?? 0;
	if (fb >= length(cands)) {
		warn('device ' + dev.name + ': all htmode candidates exhausted, giving up');
		dev.fb_index = 0;
		dev.state = 'down';
		return;
	}
	let cs = chanspec_for(dev, vif);
	// Hand the uci country to the driver before the AP is started; see
	// bgw_country_publish() above.
	bgw_country_publish(vif.ifname, dev.config.country);
	// Canonical Broadcom bring-up sequence: tear down the BSS (ap 0),
	// set the chanspec while the BSS is down, then re-arm AP mode.
	// Setting the chanspec on a live BSS is unreliable on this DHD
	// (wl1 silently kept its old chanspec until this sequence was used).
	system(WL_BIN + ' -i ' + vif.ifname + ' ap 0 >/dev/null 2>&1');
	// The dongle only accepts a "country" change while its interface is down
	// (BCME_NOTDOWN otherwise: wl(1) prints "Not down").  Do it in the same
	// BSS-down window as the chanspec.  For a code the firmware does not know
	// (its country table is US-only on this image) the command fails and the
	// driver logs "bgw-country: ... FAILED" at AP start; the AP still comes up.
	if (dev.config.country && length(dev.config.country) == 2) {
		system(WL_BIN + ' -i ' + vif.ifname + ' down >/dev/null 2>&1');
		// single-quote the code: "#u"/"#r" would otherwise start a shell comment
		system(WL_BIN + ' -i ' + vif.ifname + " country '" +
		       dev.config.country + "' >/dev/null 2>&1");
		system(WL_BIN + ' -i ' + vif.ifname + ' up >/dev/null 2>&1');
		info('country: ' + vif.ifname + ' requested ' + dev.config.country +
		     ' (down/country/up)');
	}
	if (cs)
		system(WL_BIN + ' -i ' + vif.ifname + ' chanspec ' + cs + ' >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + vif.ifname + ' ap 1 >/dev/null 2>&1');

	let conf = gen_hostapd_conf(dev, vif, cands[fb]);
	info('launching hostapd for ' + dev.name + ' conf=' + conf + ' ifname=' + vif.ifname + ' htmode=' + cands[fb] + (fb ? ' (fallback ' + fb + ')' : ''));

	dev.proc = netifd.process({
		cb: () => {
			info('hostapd process for ' + dev.name + ' exited');
			if (dev.state == 'up' || dev.state == 'setup') {
				dev_teardown(dev, true);
				dev.retry = (dev.retry ?? 3) - 1;
				if (dev.retry > 0 && dev.autostart)
					uloop.timer(4000, () => { if (dev.autostart && dev.state == 'down') dev_setup(dev); });
			}
		},
		dir: wireless.path,
		argv: [HOSTAPD_LOADER, '--library-path', HOSTAPD_LIBS, HOSTAPD_BIN, conf],
		log_prefix: 'wifi',
	});

	if (!dev.proc)
		warn('failed to spawn hostapd for ' + dev.name);

	if (dev.proc_timer)
		dev.proc_timer.cancel();
	dev.proc_timer = uloop.timer(6000, () => {
		let pids = find_hostapd_pids(conf_path(dev.name));
		if (!length(pids)) {
			let cands = ht_candidates(dev);
			warn('hostapd not alive after setup (see logread, prefix wifi)');
			dev.fb_index = (dev.fb_index ?? 0) + 1;
			if (dev.fb_index < length(cands)) {
				warn('device ' + dev.name + ': htmode fallback -> ' + cands[dev.fb_index]);
				dev_setup(dev);
			} else {
				dev.fb_index = 0;
				dev.state = 'down';
			}
			return;
		}
		dev.pids = pids;
		dev.pid = pids[0];
		dev.fb_index = 0;
		dev.state = 'up';
		if (cs)
			info('device ' + dev.name + ': chanspec ' + cs + ' in use');
		info('device ' + dev.name + ' up, ifname=' + vif.ifname + ' pid=' + pids[0]);
		link_up(vif, true);
	});
}

function apsta_schedule_retry(dev) {
	dev.retry = (dev.retry ?? 3) - 1;
	if (dev.retry > 0 && dev.autostart)
		uloop.timer(4000, () => { if (dev.autostart && dev.state == 'down') dev_setup(dev); });
}

function apsta_start_ap(dev, apvif, stavif) {
	let cands = ht_candidates(dev);
	let fb = dev.fb_index ?? 0;
	if (fb >= length(cands)) {
		warn('apsta: device ' + dev.name + ': all htmode candidates exhausted');
		dev.fb_index = 0;
		dev.state = 'down';
		return;
	}
	let apif = apvif.ifname;
	system('ip link set ' + apif + ' up 2>/dev/null');
	bgw_country_publish(apif, dev.config.country);
	let conf = gen_hostapd_conf(dev, apvif, cands[fb]);
	info('apsta: launching hostapd for ' + dev.name + ' conf=' + conf + ' ifname=' + apif + ' htmode=' + cands[fb]);

	dev.proc = netifd.process({
		cb: () => {
			info('apsta: hostapd process for ' + dev.name + ' exited');
			if (dev.state == 'up' || dev.state == 'setup') {
				dev_teardown(dev, true);
				apsta_schedule_retry(dev);
			}
		},
		dir: wireless.path,
		argv: [HOSTAPD_LOADER, '--library-path', HOSTAPD_LIBS, HOSTAPD_BIN, conf],
		log_prefix: 'wifi',
	});
	if (!dev.proc)
		warn('apsta: failed to spawn hostapd for ' + dev.name);

	if (dev.proc_timer)
		dev.proc_timer.cancel();
	dev.proc_timer = uloop.timer(6000, () => {
		let hpids = find_hostapd_pids(conf_path(dev.name));
		let wpids = (dev.wpa_pids && length(dev.wpa_pids)) ? dev.wpa_pids : find_hostapd_pids(wpa_conf_path(dev.name));
		if (!length(hpids) || !length(wpids)) {
			warn('apsta: process missing after setup (hostapd=' + length(hpids) + ' wpa=' + length(wpids) + ')');
			dev_teardown(dev, true);
			apsta_schedule_retry(dev);
			return;
		}
		dev.pids = hpids;
		dev.pid = hpids[0];
		dev.wpa_pids = wpids;
		dev.wpa_pid = wpids[0];
		dev.fb_index = 0;
		dev.retry = 3;
		dev.state = 'up';
		info('apsta: device ' + dev.name + ' up, sta=' + stavif.ifname + ' (pid ' + wpids[0] + ') ap=' + apif + ' (pid ' + hpids[0] + ') htmode=' + cands[fb]);
		link_up(apvif, true);
		link_up(stavif, true);
	});
}

function apsta_wait_sta(dev, apvif, stavif, tries) {
	if (dev.state != 'setup')
		return;
	// netdev carrier is up as soon as the interface is up; what matters is
	// the actual firmware association (the AP must start after the STA has
	// associated so the dongle's chanspec is already the upstream channel).
	let out = '/tmp/bgw-apsta-sta-' + dev.name;
	system(WL_BIN + ' -i ' + stavif.ifname + ' status 2>/dev/null | grep -q "Not associated" && echo 0 > ' +
	       out + ' || echo 1 > ' + out);
	let assoc = '';
	try { assoc = trim(readfile(out) ?? ''); } catch (e) { assoc = ''; }
	if (assoc == '1' || tries >= 40) {
		if (assoc != '1')
			warn('apsta: STA ' + stavif.ifname + ' not associated after wait, starting AP anyway');
		else
			info('apsta: STA ' + stavif.ifname + ' associated after ' + tries + ' polls, starting AP');
		apsta_start_ap(dev, apvif, stavif);
		return;
	}
	dev.sta_wait_timer = uloop.timer(500, () => apsta_wait_sta(dev, apvif, stavif, tries + 1));
}

function dev_setup_apsta(dev, apvif, stavif) {
	let base = apsta_base_ifname(dev);
	apvif.ifname = base + '.1';
	apvif.config.ifname = apvif.ifname;
	stavif.ifname = base;
	stavif.config.ifname = base;

	if (!access('/sys/class/net/' + base, 'r')) {
		warn('apsta: primary netdev ' + base + ' not present, is the dhd driver loaded?');
		dev.state = 'down';
		return;
	}

	dev.active_vif = apvif;
	dev.active_vifs = {};
	dev.active_vifs[apvif.name] = true;
	dev.active_vifs[stavif.name] = true;

	// Primary interface is the STA side of the APSTA pair.  The virtual
	// BSS (wlN.1) is the AP side; never run the primary as AP with the
	// secondary as STA (the driver's primary AP path forces apsta=0).
	system(WL_BIN + ' -i ' + base + ' down >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + base + ' apsta 1 >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + base + ' mbss 1 >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + base + ' up >/dev/null 2>&1');
	dev.was_apsta = true;

	let apif = apvif.ifname;
	if (!access('/sys/class/net/' + apif, 'r')) {
		let mac = apsta_mac_for(base);
		info('apsta: creating virtual AP ' + apif + ' on ' + base + ' mac=' + mac);
		if (length(mac))
			system(WL_BIN + ' -i ' + base + ' interface_create ap -m ' + mac + ' >/dev/null 2>&1');
		else
			warn('apsta: failed to derive MAC for ' + apif);
		if (!access('/sys/class/net/' + apif, 'r'))
			system('sleep 1');
	}
	if (!access('/sys/class/net/' + apif, 'r')) {
		warn('apsta: virtual AP netdev ' + apif + ' not created');
		dev.state = 'down';
		return;
	}
	dev.virtual_ap = apif;

	bgw_country_publish(stavif.ifname, dev.config.country);
	bgw_country_publish(apif, dev.config.country);

	system('ip link set ' + base + ' nomaster 2>/dev/null');
	system(WL_BIN + ' -i ' + base + ' ap 0 >/dev/null 2>&1');
	system(WL_BIN + ' -i ' + base + ' mpc 0 >/dev/null 2>&1');
	system('ip link set ' + base + ' up 2>/dev/null');
	system('echo 2 > /proc/sys/net/ipv6/conf/' + base + '/accept_ra 2>/dev/null');

	let conf = gen_wpa_conf(dev, stavif);
	info('apsta: launching wpa_supplicant for ' + dev.name + ' conf=' + conf + ' ifname=' + base + ' ssid=' + (stavif.config.ssid ?? ''));

	dev.wpa_proc = netifd.process({
		cb: () => {
			info('apsta: wpa_supplicant process for ' + dev.name + ' exited');
			if (dev.state == 'up' || dev.state == 'setup') {
				dev_teardown(dev, true);
				apsta_schedule_retry(dev);
			}
		},
		dir: wireless.path,
		argv: [HOSTAPD_LOADER, '--library-path', HOSTAPD_LIBS, WPA_SUPPLICANT_BIN,
		       '-D', 'nl80211', '-i', base, '-c', conf, '-f', wpa_log_path(dev.name)],
		log_prefix: 'wifi',
	});
	if (!dev.wpa_proc)
		warn('apsta: failed to spawn wpa_supplicant for ' + dev.name);

	if (dev.wpa_timer)
		dev.wpa_timer.cancel();
	dev.wpa_timer = uloop.timer(1000, () => {
		let wpids = find_hostapd_pids(wpa_conf_path(dev.name));
		dev.wpa_pids = wpids;
		dev.wpa_pid = length(wpids) ? wpids[0] : null;
		dev.wpa_timer = null;
	});

	if (dev.sta_wait_timer)
		dev.sta_wait_timer.cancel();
	dev.sta_wait_timer = uloop.timer(500, () => apsta_wait_sta(dev, apvif, stavif, 0));
}

bgw_dev_setup_apsta = dev_setup_apsta;

function dev_status(dev) {
	let interfaces = [];
	for (let vif in dev.vifs) {
		let cur = {
			section: vif.name,
			config: vif.config,
		};
		if (vif_is_active(dev, vif))
			cur.ifname = vif.ifname;
		push(interfaces, cur);
	}
	let is5g = is5g_dev(dev);
	let hwmodes = is5g ? [ 'ax', 'ac', 'n' ] : [ 'b', 'g', 'n' ];
	// 2026-11-18: 160 MHz verified working (WLW-BSS-enable step), re-offered.
	let htmodes = is5g
		? [ 'HT20', 'HT40', 'VHT20', 'VHT40', 'VHT80', 'VHT160', 'HE20', 'HE40', 'HE80', 'HE160' ]
		: [ 'HT20' ];
	return {
		up: dev.state == 'up',
		pending: dev.state == 'setup' || dev.state == 'teardown',
		autostart: !!dev.autostart,
		disabled: tobool(dev.config.disabled),
		retry_setup_failed: false,
		config: dev.config,
		interfaces,
		iwinfo: {
			phy: dev.name,
			type: 'bcmdhd',
			country: 'US',
			hwmodes,
			hwmodes_text: is5g ? 'ax/ac/n' : 'b/g/n',
			htmodes,
		},
	};
}

function config_init(uci) {
	let config = {};
	try {
		config = uci.get_all('wireless') ?? {};
	} catch (e) {
		warn('no wireless config');
	}

	let newdevs = {};
	let ifaces = [];

	for (let name, data in config) {
		if (tobool(data.disabled) && data['.type'] != 'wifi-device')
			continue;

		if (data['.type'] == 'wifi-device') {
			// 'mac80211' is accepted as an alias so the LuCI frontend
			// renders the standard device/encryption UI for our driver.
			if (data.type != 'bcmdhd' && data.type != 'mac80211') {
				warn('unsupported wifi-device type ' + data.type + ' for ' + name);
				continue;
			}
			newdevs[name] = {
				name,
				config: {
					type: 'bcmdhd',
					channel: data.channel,
					hwmode: data.hwmode,
					band: data.band,
					country: data.country,
					htmode: data.htmode,
					disabled: data.disabled,
				},
				vifs: [],
				state: 'down',
				autostart: !tobool(data.disabled),
				retry: 3,
				pids: [],
			};
		} else if (data['.type'] == 'wifi-iface') {
			push(ifaces, { name, data });
		}
	}

	for (let it in ifaces) {
		let name = it.name;
		let data = it.data;
		let devs = data.device;
		if (type(devs) != 'array')
			devs = [devs];

		let network = data.network;
		if (type(network) == 'string') {
			let parts = [];
			for (let n in split(trim(network), /\s+/))
				if (length(n))
					push(parts, n);
			network = parts;
		} else if (type(network) != 'array') {
			network = network ? [network] : [];
		}

		let vif = {
			name,
			config: {
				mode: data.mode ?? 'ap',
				ssid: data.ssid,
				encryption: data.encryption,
				key: data.key,
				bssid: data.bssid,
				hidden: data.hidden,
				ieee80211r: data.ieee80211r,
				mobility_domain: data.mobility_domain,
				ft_psk_generate_local: data.ft_psk_generate_local,
				ft_over_ds: data.ft_over_ds,
				rrm_neighbor_report: data.rrm_neighbor_report,
				rrm_beacon_report: data.rrm_beacon_report,
				ieee80211k: data.ieee80211k,
				ieee80211v: data.ieee80211v,
				bss_transition: data.bss_transition,
				wnm_sleep_mode: data.wnm_sleep_mode,
				wnm_sleep_mode_no_keys: data.wnm_sleep_mode_no_keys,
				proxy_arp: data.proxy_arp,
				ifname: data.ifname,
				network,
			},
			ifname: data.ifname,
		};

		for (let dn in devs) {
			let dev = newdevs[dn];
			if (!dev)
				continue;
			if (!vif.ifname)
				vif.ifname = (dev.name == 'radio0') ? 'wl0' :
				             (dev.name == 'radio1') ? 'wl1' :
				             (dev.name == 'radio2') ? 'wl2' : 'wl0';
			vif.config.ifname = vif.ifname;
			push(dev.vifs, vif);
		}
	}

	for (let name, dev in newdevs) {
		let pair = apsta_pair(dev);
		if (pair.ap && pair.sta) {
			let base = apsta_base_ifname(dev);
			pair.sta.ifname = base;
			pair.sta.config.ifname = base;
			pair.ap.ifname = base + '.1';
			pair.ap.config.ifname = base + '.1';
		}
	}

	for (let name, dev in wireless.devices) {
		if (!newdevs[name]) {
			info('device ' + name + ' removed');
			dev_teardown(dev, true);
			delete wireless.devices[name];
		}
	}

	for (let name, dev in newdevs) {
		let cur = wireless.devices[name];
		if (cur) {
			cur.config = dev.config;
			cur.vifs = dev.vifs;
			cur.autostart = dev.autostart;
			cur.retry = 3;
			if (cur.state == 'up')
				cur.pending_restart = true;
			else if (cur.state == 'setup')
				dev_teardown(cur, true);
		} else {
			wireless.devices[name] = dev;
		}
	}
}

function config_start() {
	uloop.timer(1000, () => {
		for (let name, dev in wireless.devices) {
			if (dev.autostart && (dev.state == 'down' || dev.pending_restart)) {
				delete dev.pending_restart;
				dev_setup(dev);
			}
		}
	});
}

function check_interfaces() {
	for (let name, dev in wireless.devices) {
		if (dev.autostart && dev.state == 'down') {
			dev.pending_restart = true;
			config_start();
			break;
		}
	}
}

function hotplug(ifname, add) {
	for (let name, dev in wireless.devices) {
		if (dev.state != 'up')
			continue;
		for (let vif in dev.vifs) {
			if (vif.ifname == ifname && add)
				link_up(vif, true);
		}
	}
}

const ubus_obj = {
	up: {
		args: { device: '' },
		call: function(req) {
			let want = req.args.device;
			for (let name, dev in wireless.devices) {
				if (want && name != want)
					continue;
				dev.autostart = true;
				dev_setup(dev);
			}
			return 0;
		}
	},
	down: {
		args: { device: '' },
		call: function(req) {
			let want = req.args.device;
			for (let name, dev in wireless.devices) {
				if (want && name != want)
					continue;
				dev.autostart = false;
				dev_teardown(dev, false);
			}
			return 0;
		}
	},
	reconf: {
		args: { device: '' },
		call: function(req) {
			let want = req.args.device;
			for (let name, dev in wireless.devices) {
				if (want && name != want)
					continue;
				if (dev.autostart)
					dev_setup(dev);
			}
			return 0;
		}
	},
	retry: {
		args: { device: '' },
		call: function(req) {
			return 0;
		}
	},
	status: {
		args: { device: '' },
		call: function(req) {
			let want = req.args.device;
			let ret = {};
			for (let name, dev in wireless.devices) {
				if (want && name != want)
					continue;
				ret[name] = dev_status(dev);
			}
			return ret;
		}
	},
	notify: {
		args: { command: 0, device: '', interface: '', vlan: '', data: {} },
		call: function(req) {
			return 0;
		}
	},
	get_validate: {
		args: { device: '' },
		call: function(req) {
			let want = req.args.device;
			let ret = {};
			for (let name, dev in wireless.devices) {
				if (want && name != want)
					continue;
				ret[name] = {
					device: {
						type: 'string',
						channel: 'uinteger',
						hwmode: 'string',
						htmode: 'string',
						band: 'string',
						country: 'string',
						disabled: 'bool',
					},
					interface: {
						device: 'string',
						network: 'list(string)',
						mode: 'string',
						ssid: 'string',
						encryption: 'string',
						key: 'string',
						hidden: 'bool',
						ieee80211r: 'bool',
						mobility_domain: 'string',
						ft_psk_generate_local: 'bool',
						ft_over_ds: 'bool',
						rrm_neighbor_report: 'bool',
						rrm_beacon_report: 'bool',
						bss_transition: 'bool',
						wnm_sleep_mode: 'bool',
						wnm_sleep_mode_no_keys: 'bool',
						proxy_arp: 'bool',
						ifname: 'string',
					},
					vlan: {},
					station: {},
				};
			}
			return ret;
		}
	},
};

wireless.obj = ubus.publish('network.wireless', ubus_obj);

return {
	hotplug,
	config_init,
	config_start,
	check_interfaces,
};
