#!/bin/sh
# bgwprio_tool.sh - BGWPRIO4 p13 记账块参考实现 (task-71 A1 附带, 2026-11-20)
# 依赖(ImmortalWrt 25.12 目标树已确认存在): /bin/sh(busybox ash) dd hexdump cmp printf
# 不依赖 od(目标树无); 不用 shell 数组; awk 仅用 POSIX 结构(数组/算术), 不用位运算函数。
#
# 用法:
#   BGWPRIODEV=/dev/mmcblk0p13 bgwprio_tool.sh verify            # 校验两副本
#   BGWPRIODEV=... bgwprio_tool.sh info                          # 打印两副本+ACTIVE
#   BGWPRIODEV=... bgwprio_tool.sh init                          # 无记录时初始化
#   BGWPRIODEV=... bgwprio_tool.sh set state2=2 next_boot_slot=2 # 读-改-写 seq+1
#
# 布局(见 P13-MARKER-ABI.md): MAIN=LBA4(偏移2048,abs 854020) SHADOW=LBA3(偏移1536,abs 854019)
# 基准是分区内偏移; /dev/mmcblk0p13 上 skip=3/4 即可; 禁碰 LBA 0-2。
set -u

DEV="${BGWPRIODEV:-/dev/mmcblk0p13}"
SKIP_SHADOW=3
SKIP_MAIN=4
MAX_SEQ=4294967294
TMP_NEW=/tmp/bgwprio_new.$$
TMP_RB=/tmp/bgwprio_rb.$$
TMP_ESC=/tmp/bgwprio_esc.$$
TMP_FIELDS=/tmp/bgwprio_f.$$
trap 'rm -f "$TMP_NEW" "$TMP_RB" "$TMP_ESC" "$TMP_FIELDS"' EXIT

die() { echo "bgwprio_tool: ERROR: $*" >&2; exit 1; }

AWKPROG='
function bxor(a,b,  r,bit,i){ r=0; bit=1; for(i=0;i<32;i++){ if((a%2)!=(b%2)) r+=bit; a=int(a/2); b=int(b/2); bit=bit*2 } return r }
BEGIN{
  K=3988292384;
  split("66 71 87 80 82 73 79 52",M," ");
  split("8 12 16 20 24 28 32 36 40 44 48 52 56 60",O," ");
  nf=0;
}
{
  if(mode=="parse"){
    n=split($0,B," ");
    ok=1; for(i=1;i<=8;i++) if(B[i]+0!=M[i]+0) ok=0;
    printf pfx"magic_ok=%d ", ok;
    for(f=1;f<=14;f++){ o=O[f]; v=B[o+1]+B[o+2]*256+B[o+3]*65536+B[o+4]*16777216; printf pfx"V%d=%d ", o, v }
    sc=B[65]+B[66]*256+B[67]*65536+B[68]*16777216;
    c=4294967295; for(i=1;i<=64;i++){ c=bxor(c,B[i]); for(j=0;j<8;j++){ if(c%2==1) c=bxor(int(c/2),K); else c=int(c/2) } }
    printf pfx"crc_calc=%d " pfx"crc_stored=%d " pfx"crc_ok=%d\n", c, sc, (sc==c)?1:0;
  } else {
    nf++; val[nf]=$2+0;
  }
}
END{
  if(mode=="build"){
    if(nf!=14){ print "BADFIELD" > "/dev/stderr"; exit 1 }
    for(k=1;k<=8;k++) B[k]=M[k];
    idx=9;
    for(f=1;f<=14;f++){ v=val[f]; for(k=0;k<4;k++){ B[idx++]=v%256; v=int(v/256) } }
    c=4294967295; for(k=1;k<=64;k++){ c=bxor(c,B[k]); for(j=0;j<8;j++){ if(c%2==1) c=bxor(int(c/2),K); else c=int(c/2) } }
    for(k=0;k<4;k++){ B[65+k]=c%256; c=int(c/256) }
    bs=sprintf("%c",92); out="";
    for(k=1;k<=68;k++) out = out bs sprintf("%03o", B[k]);
    for(k=69;k<=512;k++) out = out bs "000";
    print out;
  }
}
'

read_block() { dd if="$DEV" bs=512 skip="$1" count=1 2>/dev/null | hexdump -v -e '/1 "%u "'; }

parse_copy() {
  local bytes out pfx
  bytes=$(read_block "$1")
  [ -n "$bytes" ] || die "read LBA $1 failed ($DEV)"
  case "$1" in
    $SKIP_SHADOW) pfx=PS_;;
    *) pfx=PM_;;
  esac
  out=$(printf '%s
' "$bytes" | awk -v mode=parse -v pfx="$pfx" "$AWKPROG") || die "awk parse failed"
  eval "$out"
}

build_record() {
  awk -v mode=build "$AWKPROG" > "$TMP_ESC" || die "awk build failed"
  printf '%b' "$(cat "$TMP_ESC")" > "$TMP_NEW"
  local sz; sz=$(wc -c < "$TMP_NEW")
  [ "$sz" -eq 512 ] || die "built record size $sz != 512"
}

check_rb() {
  local out
  out=$(hexdump -v -e '/1 "%u "' < "$1" | awk -v mode=parse "$AWKPROG")
  case "$out" in *magic_ok=0*|*crc_ok=0*) die "readback invalid: $out";; esac
}

field_off() {
  case "$1" in
    state1) echo 16;; state2) echo 20;; tries1) echo 24;; tries2) echo 28;;
    sys_boots1) echo 32;; sys_boots2) echo 36;; boot_epoch) echo 40;;
    next_boot_slot) echo 44;; commit_uptime_s) echo 48;;
    user_alive1) echo 52;; user_alive2) echo 56;; os_participating) echo 60;;
    *) return 1;;
  esac
}

sum_copy() {  # $1=prefix(PS_/PM_) $2=name
  local p="$1" n="$2" f v out
  out="$n:"
  for f in magic_ok crc_ok V12 V16 V20 V24 V28 V32 V36 V40 V44 V48 V52 V56 V60; do
    eval "v=\${$p$f}"
    out="$out $f=$v"
  done
  echo "$out"
}

cmd_verify() {
  parse_copy "$SKIP_SHADOW"; parse_copy "$SKIP_MAIN"
  sum_copy PS_ "SHADOW(LBA $SKIP_SHADOW @0x0600)"
  sum_copy PM_ "MAIN(LBA $SKIP_MAIN @0x0800)"
}

active_of() {  # 需要 PS_*/PM_* 已解析; 输出 SHADOW/MAIN/NONE
  local okS=$(( (PS_magic_ok) * (PS_crc_ok) )) okM=$(( (PM_magic_ok) * (PM_crc_ok) ))
  if [ "$okS" = 1 ] && [ "$okM" = 1 ]; then
    if [ "$PM_V12" -ge "$PS_V12" ]; then echo MAIN; else echo SHADOW; fi
  elif [ "$okM" = 1 ]; then echo MAIN
  elif [ "$okS" = 1 ]; then echo SHADOW
  else echo NONE; fi
}

cmd_info() {
  cmd_verify
  echo "ACTIVE: $(active_of)"
}

do_write() {  # $1=target lba
  dd if="$TMP_NEW" of="$DEV" bs=512 seek="$1" conv=notrunc status=none 2>/dev/null || die "dd write LBA $1 failed"
  dd if="$DEV" bs=512 skip="$1" count=1 2>/dev/null > "$TMP_RB" || die "readback LBA $1 failed"
  cmp -s "$TMP_NEW" "$TMP_RB" || die "readback mismatch LBA $1"
  check_rb "$TMP_RB"
}

cmd_init() {
  parse_copy "$SKIP_SHADOW"; parse_copy "$SKIP_MAIN"
  local okS=$(( (PS_magic_ok) * (PS_crc_ok) )) okM=$(( (PM_magic_ok) * (PM_crc_ok) ))
  if [ "$okS" = 1 ] || [ "$okM" = 1 ]; then die "valid record present; refusing init (use set)"; fi
  printf '8 4\n12 1\n16 1\n20 1\n24 0\n28 0\n32 0\n36 0\n40 0\n44 0\n48 0\n52 0\n56 0\n60 0\n' | build_record
  do_write "$SKIP_SHADOW"; echo "init: SHADOW(LBA $SKIP_SHADOW) seq=1 written+verified"
  printf '8 4\n12 2\n16 1\n20 1\n24 0\n28 0\n32 0\n36 0\n40 0\n44 0\n48 0\n52 0\n56 0\n60 0\n' | build_record
  do_write "$SKIP_MAIN"; echo "init: MAIN(LBA $SKIP_MAIN) seq=2 written+verified"
}

cmd_set() {
  [ $# -ge 1 ] || die "set: need FIELD=VALUE ..."
  parse_copy "$SKIP_SHADOW"; parse_copy "$SKIP_MAIN"
  local act tgt pfx newseq f o v a fn vv
  act=$(active_of)
  case "$act" in
    MAIN)  tgt=$SKIP_SHADOW; pfx=PM;;
    SHADOW) tgt=$SKIP_MAIN;  pfx=PS;;
    *) die "no valid record; run init first";;
  esac
  eval "newseq=\${${pfx}_V12}"
  newseq=$(( newseq + 1 )); [ "$newseq" -le "$MAX_SEQ" ] || newseq=1
  {
  printf '8 4\n'
  printf '12 %d\n' "$newseq"
  for f in state1 state2 tries1 tries2 sys_boots1 sys_boots2 boot_epoch next_boot_slot commit_uptime_s user_alive1 user_alive2 os_participating; do
    o=$(field_off "$f") || die "internal: field $f"
    eval "v=\${${pfx}_V$o}"
    printf '%s %s\n' "$o" "$v"
  done
  } > "$TMP_FIELDS"
  for a in "$@"; do
    fn=${a%%=*}; vv=${a#*=}
    case "$fn" in seq|version|magic) die "field $fn is not settable";; esac
    o=$(field_off "$fn") || die "unknown field: $fn"
    case "$vv" in ""|*[!0-9]*) die "bad value for $fn: $vv";; esac
    [ "$vv" -le 4294967295 ] || die "value out of range for $fn"
    awk -v o="$o" -v v="$vv" '$1==o{$2=v} {print}' "$TMP_FIELDS" > "$TMP_FIELDS.n" && mv "$TMP_FIELDS.n" "$TMP_FIELDS"
  done
  build_record < "$TMP_FIELDS"
  do_write "$tgt"
  echo "set: wrote $( [ "$tgt" = "$SKIP_SHADOW" ] && echo SHADOW || echo MAIN )(LBA $tgt) seq=$newseq; applied: $*"
  cmd_info
}

[ -e "$DEV" ] || die "device/file not found: $DEV"
cmd="${1:-}"; [ $# -ge 1 ] && shift
case "$cmd" in
  verify) cmd_verify;;
  info) cmd_info;;
  init) cmd_init;;
  set) cmd_set "$@";;
  *) die "usage: bgwprio_tool.sh {verify|info|init|set FIELD=VALUE...} [BGWPRIODEV=...]";;
esac
