'use strict';
'require baseclass';
'require rpc';

var callSlotStatus = rpc.declare({
	object: 'luci.bgw-slot',
	method: 'status'
});

return baseclass.extend({
	title: '当前槽位',

	load: function() {
		return L.resolveDefault(callSlotStatus(), {});
	},

	render: function(info) {
		info = info || {};

		if (info.error)
			return E('p', {}, '读取槽位信息失败：' + info.error);

		var slotText;
		if (info.slot == 1)
			slotText = '槽位 1（Slot 1）· 内核/rootfs 分区 ' + (info.rootfs_dev || '?');
		else if (info.slot == 2)
			slotText = '槽位 2（Slot 2）· 内核/rootfs 分区 ' + (info.rootfs_dev || '?');
		else
			slotText = '未知（root=' + (info.root_dev || '?') + '）';

		var seqText = '槽位1=' + (info.seq_slot1 || '?') + ' / 槽位2=' + (info.seq_slot2 || '?');
		var s1 = parseInt(info.seq_slot1, 10), s2 = parseInt(info.seq_slot2, 10);
		if (!isNaN(s1) && !isNaN(s2))
			seqText += '（下次启动：槽位 ' + (s2 > s1 ? 2 : 1) + '）';

		var kernel = (info.kernel || '').replace(/^Linux version\s+/, '');
		if (kernel)
			kernel = kernel.replace(/^(\S+)\s+\((.*?)\)\s+\(.*?\)\s+/, '$1 $2 ');

		var fields = [
			'当前槽位', slotText,
			'启动分区 (rootfs / bootfs)', (info.rootfs_dev || '?') + ' / ' + (info.bootfs_dev || '?'),
			'mdata 启动序号', seqText,
			'启动次数 (boot.id)', info.boot_id || '?',
			'最近一次启动提交', info.last_commit || '?',
			'内核', kernel || '?'
		];

		var table = E('table', { 'class': 'table' });
		for (var i = 0; i < fields.length; i += 2) {
			table.appendChild(E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td left', 'width': '33%' }, [ fields[i] ]),
				E('td', { 'class': 'td left', 'style': 'word-break: break-all' }, [ fields[i + 1] ])
			]));
		}
		return table;
	}
});
