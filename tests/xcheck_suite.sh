#!/bin/sh
# Python tools -> C parsers. Uses the throwaway key in build/testkey (made by the Makefile) and the firmware in ../build.
set -u
cd "$(dirname "$0")"
W=build/x; mkdir -p $W
S="python3 ../tools/yuna_sign.py"; M="python3 ../tools/make_pack.py"; K=build/testkey/yuna_signing_key.pem
fail=0
# a copy of the real firmware with its version tag set to 9.9.9 (the signer checks the tag)
python3 -c "
import struct; d=bytearray(open('../build/yuna_voice.bin','rb').read()); i=d.find(b'YUNAFWV\\0'); struct.pack_into('<I',d,i+8,9909); open('build/x/fw999.bin','wb').write(d)"
$S sign $K ../build/yuna_voice.bin 9.9.9 $W/NOPE.UPD 2>/dev/null && { echo "signer accepted a version that differs from the image's tag"; fail=1; }
$S sign $K $W/fw999.bin 9.9.9 $W/YUNA.UPD >/dev/null || { echo "signing failed"; fail=1; }
./xcheck upd $W/YUNA.UPD expect_ok >/dev/null || { echo "signed update refused by C"; fail=1; }
python3 - <<'EOF'
d = open('build/x/YUNA.UPD', 'rb').read()
def w(n, b): open('build/x/' + n, 'wb').write(b)
w('T_IMG.UPD', d[:5000] + bytes([d[5000] ^ 1]) + d[5001:])
w('T_VER.UPD', d[:20] + bytes([d[20] ^ 1]) + d[21:])
w('T_SIG.UPD', d[:470] + bytes([d[470] ^ 0x80]) + d[471:])
w('T_TRUNC.UPD', d[:-1])
w('T_HDR.UPD', d[:300] + b'\x01' + d[301:])
w('T_PROD.UPD', d[:12] + b'X' + d[13:])
EOF
rm -rf $W/otherkey; $S keygen $W/otherkey >/dev/null && $S sign $W/otherkey/yuna_signing_key.pem $W/fw999.bin 9.9.9 $W/T_KEY.UPD >/dev/null
for t in T_IMG T_VER T_SIG T_TRUNC T_HDR T_PROD T_KEY; do
  ./xcheck upd $W/$t.UPD expect_fail >/dev/null || { echo "C accepted $t"; fail=1; }
  $S verify build/testkey/ykey.h $W/$t.UPD >/dev/null && { echo "python accepted $t"; fail=1; }
done
python3 - <<'EOF'
import struct
R = 232 * 512
d = bytearray(R * 8)
struct.pack_into('<II', d, 0, 0x314E4C59, 3)
for k, (s, n) in enumerate([(1, 3), (4, 2), (6, 2)]): struct.pack_into('<II', d, 8 + 8 * k, s, n)
open('build/x/LINEX.BIN', 'wb').write(d)
open('build/x/subs.txt', 'w').write("one\ntwo\n3: three\n")
EOF
$M $W/LINEX.BIN $W/PK1.YPK --id SNARIEL_BAND --when any --models SNARIEL --weight 30 --subs $W/subs.txt >/dev/null && ./xcheck ypk $W/PK1.YPK expect_ok >/dev/null || { echo "pack 1"; fail=1; }
$M $W/LINEX.BIN $W/PK2.YPK --id BAND3 --when all --models SNARIEL,DROME --weight 100 >/dev/null && ./xcheck ypk $W/PK2.YPK expect_ok >/dev/null || { echo "pack 2"; fail=1; }
$M $W/LINEX.BIN $W/PK3.YPK --id COMMUNITY1 --title "Fan lines" >/dev/null && ./xcheck ypk $W/PK3.YPK expect_ok >/dev/null || { echo "pack 3"; fail=1; }
./xcheck ypk $W/LINEX.BIN expect_fail >/dev/null || { echo "plain LINE file accepted as a pack"; fail=1; }
[ $fail = 0 ] && echo "xcheck: tools <-> firmware parsers agree (15 cases)" || echo "xcheck: FAILED"
exit $fail
