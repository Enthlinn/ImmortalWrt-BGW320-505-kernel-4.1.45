#!/bin/sh
# /lib/upgrade/mdata-bump.sh -- task-72 (v12): S5 slot-switch via mdata seq bump.
# Sourced by /lib/upgrade/platform.sh (W3); runs in stage2 (RAM root).
#
# mdata entry chain, all u32 BIG-endian (Lead-verified against the four
# backups in work/release/backups/2026-11-20/ and PLAN-V13.md section 1.3):
#   entry+0  nextEntryOffset (value relative to entry+4; 0 = chain end)
#   entry+4  dataOffset      (value relative to entry+8)
#   entry+8  dataLength
#   entry+12 hdrCrc          = raw CRC32 over entry[0..11]
#   entry+16 filename (NUL-terminated); data at entry+8+dataOffset;
#            dataCrc (u32 BE) directly after the data.
#   dataCrc = raw CRC32 over entry+16 .. data end (filename+pad+data).
#   raw CRC32 = zlib.crc32(region) XOR 0xFFFFFFFF (init 0xFFFFFFFF, no final
#   inversion). Fixtures: slot1 cferam.000 dataCrc a9afd0e9 (data 019), slot2
#   fb5e3b8e (data 020); committed 0b575657 (data 1); squash 63303a25 (data 1);
#   chain ends with an entry at 0x068 whose nextEntryOffset=0.
#   Live entry map (both slots identical): squash@0x000 data@0x017 len 1,
#   cferam.000@0x020 data@0x03B len 3, committed@0x048 data@0x062 len 1.
#
# The bump parses the chain instead of hardcoding offsets, then patches ONLY
# the cferam.000 data (3 bytes) + its dataCrc (4 bytes) with ONE 7-byte dd
# write per copy. squash is never modified; committed is only rewritten to
# '1' in place (1 data byte + recomputed dataCrc) when it is not already 1,
# idempotently on both copies, never fatal (Lead ruling m00812).
# Fail-closed seq ceiling (P1): max(slot1,slot2) seq >= 998 REFUSES the bump
# and returns 1 before any mdata write. 999->000 wrap is deliberately NOT
# corrected: 000 always loses the ROM max-seq election
# (dev_bcm63xx_emmc_common.c:191-230), so a wrap would pin the target slot
# silently forever. 998 is the vendor-package marker (the ROM may load it
# with committed=0); it is not an incrementable baseline. Recovery = rescue
# image or manual seq normalization of both slots.
# Write order: shadow copy first, then primary; each followed by a full
# re-parse readback (hdrCrc + seq + dataCrc + untouched entries). Any
# mismatch aborts the whole upgrade nonzero (platform.sh then exits 3: no
# reboot, old slot stays selected).
# ROM slot pick (dev_bcm63xx_emmc_common.c:114-146,191-230): stage-1 compares
# the two mdata seq/committed sets and boots the larger seq for
# BOOT_SET_NEW_IMAGE, else the smaller. Bumping the INACTIVE slot above the
# active one switches slots on the next single power-on.

# current-slot mdata device nodes; env-overridable for host-side fixture tests
BGW_MDATA_S1_PRIMARY=${BGW_MDATA_S1_PRIMARY:-/dev/mmcblk0p4}
BGW_MDATA_S1_SHADOW=${BGW_MDATA_S1_SHADOW:-/dev/mmcblk0p5}
BGW_MDATA_S2_PRIMARY=${BGW_MDATA_S2_PRIMARY:-/dev/mmcblk0p8}
BGW_MDATA_S2_SHADOW=${BGW_MDATA_S2_SHADOW:-/dev/mmcblk0p9}
BGW_MDATA_READBYTES=4096

bgw_mdata_log() {
	echo "mdata-bump: $1" > /dev/console 2>/dev/null
	echo "mdata-bump: $1" >> /tmp/bgw-sysupgrade.log 2>/dev/null
}

bgw_mdata_die() {
	bgw_mdata_log "ERROR: $1"
	exit 1
}

# first N bytes of a block device as one lowercase hex string
bgw_mdata_hex_of_part() {
	dd if="$1" bs="$BGW_MDATA_READBYTES" count=1 2>/dev/null | hexdump -v -e '/1 "%02x"'
}

# locate cferam.000 / committed / squash entries. Prints one line per match:
#   name entry_off data_off datalen hdrok
# STRUCTBAD + exit 1 on structural anomalies. BEGIN-only awk, no stdin.
bgw_mdata_locate() {
	awk -v h="$1" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	function u32(hh, o,  v,i){ v=0; for(i=0;i<8;i++){ v=v*16+h2d(substr(hh,o+i,1)) } return v }
	function bxor(a,b,  r,bit,i){ r=0; bit=1; for(i=0;i<32;i++){ if((a%2)!=(b%2)) r+=bit; a=int(a/2); b=int(b/2); bit=bit*2 } return r }
	function crcraw(hh, from, to,  c,i,byte,j){
		c=4294967295
		for(i=from;i<to;i++){
			byte=h2d(substr(hh,i*2+1,1))*16+h2d(substr(hh,i*2+2,1))
			c=bxor(c,byte)
			for(j=0;j<8;j++){ if(c%2==1) c=bxor(int(c/2),3988292384); else c=int(c/2) }
		}
		return c
	}
	function byteat(hh, i){ return h2d(substr(hh,i*2+1,1))*16+h2d(substr(hh,i*2+2,1)) }
	BEGIN{
		NCFERAM="63666572616d2e303030"    # cferam.000 (name bytes, no NUL)
		NCOMM="636f6d6d6974746564"        # committed
		NSQUASH="737175617368"            # squash
		e=0; guard=0
		while(guard++<32){
			if(e<0 || e+16>4096){ print "STRUCTBAD"; exit 1 }
			next_r=u32(h,e*2+1); doff=u32(h,e*2+9); dlen=u32(h,e*2+17); hdrcrc=u32(h,e*2+25)
			if(next_r==0) break
			namelen=0
			while(byteat(h,e+16+namelen)!=0){ namelen++; if(namelen>40){ print "STRUCTBAD"; exit 1 } }
			if(e+8+doff+dlen>4096){ print "STRUCTBAD"; exit 1 }
			nm=""
			for(i=0;i<namelen;i++) nm=nm substr(h,e*2+33+i*2,2)
			data=e+8+doff
			hok=0; if(crcraw(h,e,e+12)==hdrcrc) hok=1
			if(nm==NCFERAM)      print "cferam.000", e, data, dlen, hok
			else if(nm==NCOMM)   print "committed", e, data, dlen, hok
			else if(nm==NSQUASH) print "squash", e, data, dlen, hok
			e=e+4+next_r
		}
	}'
}

# standalone raw CRC32 of hex region [from,to); prints 8 lowercase hex digits
# NOTE: busybox awk printf "%08x" clamps values >= 2^31 to 7fffffff, so the
# hex digits are produced by pure division (hx8) instead of printf %x.
bgw_mdata_calc_crc() {
	LC_ALL=C awk -v h="$1" -v from="$2" -v to="$3" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	function hx8(v,  s,i,d,p,k){ s=""; for(i=7;i>=0;i--){ p=1; for(k=0;k<i;k++) p=p*16; d=int(v/p)%16; s=s substr("0123456789abcdef",d+1,1) } return s }
	function bxor(a,b,  r,bit,i){ r=0; bit=1; for(i=0;i<32;i++){ if((a%2)!=(b%2)) r+=bit; a=int(a/2); b=int(b/2); bit=bit*2 } return r }
	BEGIN{
		c=4294967295
		for(i=from;i<to;i++){
			byte=h2d(substr(h,i*2+1,1))*16+h2d(substr(h,i*2+2,1))
			c=bxor(c,byte)
			for(j=0;j<8;j++){ if(c%2==1) c=bxor(int(c/2),3988292384); else c=int(c/2) }
		}
		printf "%s", hx8(c)
	}'
}

# hex byte string -> ascii (e.g. 303139 -> 019); used for the 3-char seqs
bgw_mdata_hex2ascii() {
	LC_ALL=C awk -v h="$1" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	BEGIN{
		for(i=1;i<length(h);i+=2) printf "%c", h2d(substr(h,i,1))*16+h2d(substr(h,i+1,1))
	}';
}

# 3-char seq of one partition copy; empty output on any failure
bgw_mdata_seq_of() {
	hex=$(bgw_mdata_hex_of_part "$1") || return 1
	[ -n "$hex" ] || return 1
	row=$(bgw_mdata_locate "$hex" | awk '$1=="cferam.000" && $5==1 {print $3, $4}')
	[ -n "$row" ] || return 1
	set -- $row
	[ "$2" = 3 ] || return 1
	bgw_mdata_hex2ascii $(echo "$hex" | awk -v o="$1" '{ print substr($0, o*2+1, 6) }')
}

# full re-parse verify of one copy after patch. Checks: entries present,
# hdrCrc ok, cferam seq == expected, stored dataCrc at data+dlen equals a
# fresh raw CRC over entry+16..data end, committed/squash payloads still 1.
bgw_mdata_verify() {
	part="$1"; seq="$2"
	hex=$(bgw_mdata_hex_of_part "$part") || return 1
	[ -n "$hex" ] || return 1
	bgw_mdata_locate "$hex" > /tmp/bgw-mdata-ent.$$
	[ -s /tmp/bgw-mdata-ent.$$ ] || { rm -f /tmp/bgw-mdata-ent.$$; return 1; }
	ok=1
	row=$(awk '$1=="cferam.000"{print $2, $3, $4, $5}' /tmp/bgw-mdata-ent.$$)
	[ -n "$row" ] || { bgw_mdata_log "$part: cferam entry missing in readback"; ok=0; }
	if [ "$ok" = 1 ]; then
		set -- $row
		e_off="$1"; d_off="$2"; d_len="$3"; hdr_ok="$4"
		[ "$hdr_ok" = 1 ] || { bgw_mdata_log "$part: cferam hdrCrc bad"; ok=0; }
		[ "$d_len" = 3 ] || { bgw_mdata_log "$part: cferam datalen $d_len"; ok=0; }
		seq_read=$(bgw_mdata_hex2ascii $(echo "$hex" | awk -v o="$d_off" '{ print substr($0, o*2+1, 6) }'))
		[ "$seq_read" = "$seq" ] || { bgw_mdata_log "$part: seq got $seq_read want $seq"; ok=0; }
		stored=$(echo "$hex" | awk -v o="$((d_off + d_len))" '{ print substr($0, o*2+1, 8) }')
		want=$(bgw_mdata_calc_crc "$hex" "$((e_off + 16))" "$((d_off + d_len))")
		[ "$stored" = "$want" ] || { bgw_mdata_log "$part: dataCrc stored $stored want $want"; ok=0; }
	fi
	row=$(awk '$1=="committed"{print $3}' /tmp/bgw-mdata-ent.$$)
	if [ -n "$row" ]; then
		p=$(echo "$hex" | awk -v o="$row" '{ print substr($0, o*2+1, 2) }')
		[ "$p" = "31" ] || { bgw_mdata_log "$part: committed payload changed"; ok=0; }
	fi
	row=$(awk '$1=="squash"{print $3}' /tmp/bgw-mdata-ent.$$)
	if [ -n "$row" ]; then
		p=$(echo "$hex" | awk -v o="$row" '{ print substr($0, o*2+1, 2) }')
		[ "$p" = "31" ] || { bgw_mdata_log "$part: squash payload changed"; ok=0; }
	fi
	rm -f /tmp/bgw-mdata-ent.$$
	[ "$ok" = 1 ]
}

# patch one partition copy in place; returns 0 only after verified readback
bgw_mdata_patch_copy() {
	part="$1"; seq="$2"
	hex=$(bgw_mdata_hex_of_part "$part") || bgw_mdata_die "$part: read failed"
	[ -n "$hex" ] || bgw_mdata_die "$part: empty read"
	row=$(bgw_mdata_locate "$hex" | awk '$1=="cferam.000"{print $2, $3, $4, $5}')
	[ -n "$row" ] || bgw_mdata_die "$part: cferam.000 entry not found"
	set -- $row
	e_off="$1"; d_off="$2"; d_len="$3"
	[ "$d_len" = 3 ] || bgw_mdata_die "$part: unexpected cferam datalen $d_len"
	[ "$4" = 1 ] || bgw_mdata_die "$part: cferam hdrCrc already bad; refusing to patch"
	crow=$(bgw_mdata_locate "$hex" | awk '$1=="committed"{print $2, $3}')
	[ -n "$crow" ] || bgw_mdata_die "$part: committed entry not found"
	set -- $crow
	ce_off="$1"; cd_off="$2"
	cp=$(echo "$hex" | awk -v o="$cd_off" '{ print substr($0, o*2+1, 2) }')
	[ "$cp" = "31" ] || bgw_mdata_log "$part: committed payload is '$cp'; will rewrite to 1 (idempotent)"
	# new 3-byte data, patched hex, new dataCrc over entry+16..data end
	newhex=$(printf '%s' "$seq" | hexdump -v -e '/1 "%02x"')
	patched=$(echo "$hex" | awk -v d_off="$d_off" -v nd="$newhex" '{ print substr($0,1,d_off*2) nd substr($0,d_off*2+7) }')
	want_crc=$(bgw_mdata_calc_crc "$patched" "$((e_off + 16))" "$((d_off + d_len))")
	# one 7-byte patch: 3 data bytes + 4 dataCrc bytes (BE), written at data_off
	LC_ALL=C awk -v hx="$newhex$want_crc" '
	function h2d(c){ return index("0123456789abcdef", c) - 1 }
	BEGIN{
		for(i=1;i<length(hx);i+=2){
			v=h2d(substr(hx,i,1))*16+h2d(substr(hx,i+1,1))
			printf "%c", v
		}
	}' > /tmp/bgw-mdata-patch.$$
	[ "$(wc -c < /tmp/bgw-mdata-patch.$$)" = 7 ] || bgw_mdata_die "$part: patch.bin build failed"
	dd if=/tmp/bgw-mdata-patch.$$ of="$part" bs=1 seek="$d_off" conv=notrunc 2>/dev/null || bgw_mdata_die "$part: dd write failed"
	rm -f /tmp/bgw-mdata-patch.$$
	sync
	# committed != 1 would make the ROM skip this slot even with the bumped seq
	# (dev_bcm63xx_emmc_common.c:226: needs committed=1 or seq=998); rewrite it
	# idempotently on both copies instead of dying.
	if [ "$cp" != "31" ]; then
		newhex2=$(echo "$hex" | awk -v d_off="$d_off" -v nd="$newhex" -v cd_off="$cd_off" '{
			s=substr($0,1,d_off*2) nd substr($0,d_off*2+7)
			s=substr(s,1,cd_off*2) "31" substr(s,cd_off*2+3)
			print s }')
		ccrc=$(bgw_mdata_calc_crc "$newhex2" "$((ce_off + 16))" "$((cd_off + 1))")
		# 5-byte patch: 1 data byte (0x31) at cd_off, 4 BE dataCrc bytes after it
		LC_ALL=C awk -v crc="$ccrc" '
		function h2d(c){ return index("0123456789abcdef", c) - 1 }
		BEGIN{
			printf "%c", 49
			for(i=1;i<=8;i+=2) printf "%c", h2d(substr(crc,i,1))*16+h2d(substr(crc,i+1,1))
		}' > /tmp/bgw-mdata-patch2.$$ || bgw_mdata_die "$part: committed patch build failed"
		[ "$(wc -c < /tmp/bgw-mdata-patch2.$$)" = 5 ] || bgw_mdata_die "$part: committed patch.bin build failed"
		dd if=/tmp/bgw-mdata-patch2.$$ of="$part" bs=1 seek="$cd_off" conv=notrunc 2>/dev/null || bgw_mdata_die "$part: committed dd write failed"
		rm -f /tmp/bgw-mdata-patch2.$$
		sync
		bgw_mdata_log "$part: committed rewritten to 1, dataCrc $ccrc"
	fi
	bgw_mdata_verify "$part" "$seq" || bgw_mdata_die "$part: readback verify failed"
	bgw_mdata_log "$part: patched cferam.000 -> $seq, dataCrc $want_crc, readback OK"
	return 0
}

# public: bump the inactive slot (arg = target slot number 1|2), mdata only.
# Env from /tmp/bgw-slot.env: MDATA_PRIMARY / MDATA_SHADOW (target slot).
# Work runs in a subshell so bgw_mdata_die (exit) only kills the work,
# not the sourcing stage2 shell; the function returns 1 for platform.sh.
bgw_mdata_mark_next_boot() {
	slot="$1"
	[ "$slot" = 1 ] || [ "$slot" = 2 ] || { bgw_mdata_log "ERROR: bad slot '$slot'"; return 1; }
	[ -n "$MDATA_PRIMARY" ] || { bgw_mdata_log "ERROR: MDATA_PRIMARY not set (platform_pre_upgrade env missing)"; return 1; }
	[ -n "$MDATA_SHADOW" ] || { bgw_mdata_log "ERROR: MDATA_SHADOW not set"; return 1; }
	[ -b "$MDATA_PRIMARY" ] || [ -f "$MDATA_PRIMARY" ] || { bgw_mdata_log "ERROR: $MDATA_PRIMARY not a block device"; return 1; }
	[ -b "$MDATA_SHADOW" ] || [ -f "$MDATA_SHADOW" ] || { bgw_mdata_log "ERROR: $MDATA_SHADOW not a block device"; return 1; }
	# ---- fail-closed seq-ceiling gate, BEFORE any mdata write ------------
	# current seq from both slots (primary first, shadow as fallback)
	s1=$(bgw_mdata_seq_of "$BGW_MDATA_S1_PRIMARY" 2>/dev/null) || s1=$(bgw_mdata_seq_of "$BGW_MDATA_S1_SHADOW" 2>/dev/null) || s1=""
	s2=$(bgw_mdata_seq_of "$BGW_MDATA_S2_PRIMARY" 2>/dev/null) || s2=$(bgw_mdata_seq_of "$BGW_MDATA_S2_SHADOW" 2>/dev/null) || s2=""
	[ -n "$s1" ] || [ -n "$s2" ] || { bgw_mdata_log "ERROR: cannot read seq from slot1 or slot2 mdata"; return 1; }
	n1=0; n2=0
	case "$s1" in [0-9][0-9][0-9]) n1=$(awk -v s="$s1" 'BEGIN{printf "%d", s+0}');; esac
	case "$s2" in [0-9][0-9][0-9]) n2=$(awk -v s="$s2" 'BEGIN{printf "%d", s+0}');; esac
	m=$n1; [ "$n2" -gt "$m" ] && m=$n2
	if [ "$m" -ge 998 ]; then
		bgw_mdata_log "ERROR: seq ceiling reached: slot1=$s1 slot2=$s2 (max=$m >= 998). 998 is the vendor-package marker (the ROM may load it with committed=0) and must not be treated as an incrementable baseline; 999+1 would wrap to 000, which always loses the ROM max-seq election (dev_bcm63xx_emmc_common.c:191-230) and would pin the target slot forever. This tool refuses to bump mdata. Recovery: boot the rescue image or manually normalize both slots' seq numbers, then retry the upgrade."
		return 1
	fi
	seqn=$(( (m + 1) % 1000 ))
	seq3=$(printf '%03d' "$seqn")
	bgw_mdata_log "slot seqs: slot1=$s1 slot2=$s2 -> next=$seq3 (target slot $slot)"
	(
		# shadow first, then primary (PLAN-V13 1.3 step 5)
		bgw_mdata_patch_copy "$MDATA_SHADOW" "$seq3" || bgw_mdata_die "shadow copy patch failed"
		bgw_mdata_patch_copy "$MDATA_PRIMARY" "$seq3" || bgw_mdata_die "primary copy patch failed"
		sync
		exit 0
	)
}
