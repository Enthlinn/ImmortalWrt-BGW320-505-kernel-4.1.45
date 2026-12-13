'use strict';
'require view';
'require fs';
'require ui';

return view.extend({
	load: function() {
		return fs.exec('/usr/sbin/bgw-eth0-lan', ['status']);
	},

	render: function(res) {
		var out = (res && res.stdout) || (res && res.stderr) || '';

		function run(ev, arg) {
			ev.preventDefault();
			ev.currentTarget.disabled = true;
			return fs.exec('/usr/sbin/bgw-eth0-lan', [arg]).then(function(r) {
				ui.addNotification(null, E('p', ((r.stdout || '') + (r.stderr || '')).trim() || arg), 'info');
				window.location.reload();
			}).catch(function(e) {
				ui.addNotification(null, E('p', String(e)), 'danger');
			});
		}

		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, _('eth0 as LAN port')),
			E('div', { 'class': 'cbi-map-descr' }, [
				E('p', {}, _('This port (eth0) is the 1 GbE Ethernet jack that acts as the WAN port in GBE mode.')),
				E('p', {}, _('In SFP/AE mode the WAN role is taken by sfp0, so eth0 is free. Enable this to put it into the LAN bridge (br-lan).')),
				E('p', {}, _('Note: the 5 GbE port (eth4) is already a LAN port, and eth1-eth3 are 1 GbE LAN ports.'))
			]),
			E('div', { 'class': 'cbi-section' }, [
				E('pre', { 'style': 'white-space:pre-wrap;font-family:monospace' }, out),
				E('div', { 'style': 'margin-top:1em' }, [
					E('button', { 'class': 'cbi-button cbi-button-apply', 'click': function(ev) { return run(ev, 'on'); } }, _('Enable eth0 as LAN')),
					' ',
					E('button', { 'class': 'cbi-button cbi-button-reset', 'click': function(ev) { return run(ev, 'off'); } }, _('Disable'))
				])
			])
		]);
	}
});
