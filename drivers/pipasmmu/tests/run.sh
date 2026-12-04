#!/usr/bin/env bash
# run.sh -- host tests of pipasmmu: the plain C core against a model of the SMMU, then mutants (every mutant must be caught).
set -euo pipefail
T=$(cd "$(dirname "$0")" && pwd); D=$T/..; B=$(mktemp -d); trap 'rm -rf "$B"' EXIT; export ASAN_OPTIONS=detect_leaks=0
CF=(-std=c11 -Wall -Wextra -Wno-misleading-indentation -I"$D")
cc "${CF[@]}" -Werror -c "$D/smmu_core.c" -o "$B/core.o"
cc "${CF[@]}" -fsanitize=undefined,address -fno-sanitize-recover "$T/smmu_core_tests.c" "$D/smmu_core.c" -o "$B/t"
timeout 60 "$B/t"
cc "${CF[@]}" -Werror -c "$D/bdf_core.c" -o "$B/bdf.o"
cc "${CF[@]}" -fsanitize=undefined,address -fno-sanitize-recover "$T/bdf_core_tests.c" "$D/bdf_core.c" -o "$B/tb"
timeout 60 "$B/tb"
echo "== static checks of smmu-run.cmd and smmu_drv.c"
python3 -I - "$D" <<'EOP'
import sys,re
d=sys.argv[1]; s=open(d+'/smmu-run.cmd',encoding='ascii',newline='').read()
L=s.split('\r\n'); assert '\n' not in s.replace('\r\n',''), 'not CRLF'
i=L.index(':run'); j=L.index('call :wlangate'); k=[n for n,l in enumerate(L) if '/v SmmuWrite /t REG_DWORD /d 1' in l]
assert s.count('call :wlangate')==1 and len(k)==1 and i<L.index('if not "%WRM%"=="1" goto :run2')<j<L.index(':run2')<k[0], 'the wlan gate must run before SmmuWrite is armed'
assert 'exit /b 3' in L[j+1] and L[j+1].startswith('if errorlevel 1'), 'the gate must stop the run'
assert s.count('goto :run2')==3
f=L.index('call :bdfgate')
assert j<f<L.index(':run2') and L[f-1]=='if not "%BDW%"=="1" goto :nobdf' and L[f+1].startswith('if errorlevel 1 ') and L[f+1].endswith('exit /b 3'), 'the bdf gate must stop the run'
y=[n for n,l in enumerate(L) if '/v BdfWrite /t REG_DWORD /d %BDW%' in l]
assert len(y)==1 and y[0]<k[0] and 'BdfWrite X' in L[y[0]+1] and 'exit /b 3' in L[y[0]+2], 'BdfWrite must be set and read back before SmmuWrite'
assert 'NT_SUCCESS(SmPut(b->c->Par, L"BdfOld"' in open(d+'/smmu_drv.c').read() and 'NT_SUCCESS(ZwFlushKey(b->c->Par));' in open(d+'/smmu_drv.c').read() and s.count('echo BASETIME=')==2
assert s.index('goto :bdfend')<s.index('echo FORMAT=2') and s.count('FORMAT=2\r\n')==1, 'bdf runs never reach the marker'
m=L.index('if not "%CBM%"=="1" goto :run2')
assert j<m<L.index(':run2') and L[m+1]=='call :dispgate' and L[m+2].startswith('if errorlevel 1 ') and L[m+2].endswith('exit /b 3'), 'the display gate must stop the run'
g='\n'.join(L[L.index(':dispgate'):L.index('rem hash : H = SHA256 of pipasmmu.sys, exactly 64 hex digits, else empty')])
for t in ['ReadSeen X\nif not "!X!"=="0x2" exit /b 1','WriteSeen X\nif not "!X!"=="0x0" exit /b 1','if not "!X!"=="0x1000005" exit /b 1','DispCode X\ncall :get "%RUN%" DisplayCb Y\nset "DWHY=the display bank is not usable, DispCode !X!, !Y!"\nif not "!X!"=="0x1" exit /b 1\ncall :samedrv','if not defined H exit /b 1\nif /i not "!X!"=="!H!" exit /b 1']: assert t in g, t
z=[n for n,l in enumerate(L) if l.startswith('sc start pipasmmu')]
assert len(z)==1 and L[z[0]-2]=='call :hash' and '"!H!"=="!WSHA!"' in L[z[0]-1] and 'exit /b 3' in L[z[0]-1], 'hash right before the start'
w=s[s.index('\r\n:wwords\r\n'):s.index('\r\n:usage\r\n')].split('\r\n')
assert w[2].startswith('if not "%~2"=="PCIE_ONLY"') and w[3].startswith('if "%~3"==""') and w[3].endswith('exit /b 2') and w[4].startswith('if not "%~3"=="DISPLAY_CB"') and w[5].startswith('if not "%~4"=="VA64_UNKNOWN_OK"') and w[5].endswith('exit /b 2') and w[6:8]==['set "CBM=1"','set "VAO=1"'], 'write needs all three words'
assert s.count('set "VAO=1"')==2 and s.count('set "CBM=1"')==1 and s.count('set "VAO=0"')==1 and L[L.index('if "%~2"=="" goto :run')+1].startswith('if not "%~2"=="VA64_UNKNOWN_OK"')
va=[n for n,l in enumerate(L) if 'get "%PAR%" SmmuVaOk X' in l]
assert len(va)==1 and va[0]<k[0] and '=="0x%VAO%"' in L[va[0]+1] and 'exit /b 3' in L[va[0]+1], 'SmmuVaOk must be read back before SmmuWrite is armed'
assert 'SmmuCbMode SmmuVaOk BdfWrite BdfRead SmmuRead) do reg add' in s and 'if "%RDM%%WRM%"=="20" set "KEEP=1"' in L
for f in ('/smmu_drv.c','/smmu_core.c'):
    import re
    t=re.sub(r'/\*.*?\*/','',open(d+f).read(),flags=re.S)
    for b in ('GICD','0x17A0','SCR0','SM_CBAR','CBA2R','gr1(','SM_CB_FSR','SM_CB_TCR','CBREG'): assert b not in t.replace('(also FSR, CBAR, TTBR)',''), 'register access that must be gone: '+b+' in '+f
q=[n for n,l in enumerate(L) if '/v SmmuCbMode /t REG_DWORD /d %CBM%' in l]
assert len(q)==1 and q[0]<k[0] and 'SmmuCbMode' in L[q[0]+1] and 'exit /b 3' in L[q[0]+2], 'SmmuCbMode must be set and read back before SmmuWrite is armed'
assert s.count('echo CB=!CB!')==1 and 'if not "!LN!"=="7"' in s, 'marker v2 has exactly 7 lines'
c=open(d+'/smmu_drv.c').read(); b=c[c.index('static ULONG SmCheckServices('):c.index('static ULONG SmCheckIort(')]
assert 'if (!sm_wlan_start_ok((int)have, start)) res = SMD_WLANSTART;' in b
e=c[c.index('NTSTATUS DriverEntry('):]; assert e.index('SmCheckServices(c.Run)')<e.index('SmRun(&c, wrm, cbm, vaok)')
assert e.index('code = SMD_NEWCB;')<e.index('code = SMD_VAUNK;')<e.index('SmCheckServices(c.Run)') and 'else if (!bdw && cbm != SM_CB_DISPLAY) code = SMD_NEWCB;' in e and 'else if (!bdw && vaok != 1) code = SMD_VAUNK;' in e and 'SmPutD(c.Par, L"SmmuVaOk", 0)' in e and '(rdm || cbm || vaok)' in e
m=[l for l in c.split('\n') if 'MmMapIoSpaceEx(' in l]
assert len(m)==3 and 'c->Cb = ' in m[0] and 'PAGE_SIZE, PAGE_READONLY | PAGE_NOCACHE' in m[0] and 'c->Gr0 = ' in m[1] and ', PAGE_SIZE, (wrm ?' in m[1] and 'pa, size, prot' in m[2], 'one GR0 page, one read only page of the display bank, BDF'
assert 'cbm > SM_CB_DISPLAY || vaok > 1) code = SMD_BADVAL' in e and 'SmPutD(c.Par, L"SmmuCbMode", 0)' in e and 'SM_BUILD  0x01000005UL' in c
assert open(d+'/pipasmmu.rc').read().count('1.0.0.5')==2
print('ok: wlan gate is before arming in the cmd, and before SmRun in the driver')
EOP
echo "== mutants (each line: the same tests over a broken core)"
surv=0
SRC=smmu_core
mut(){ python3 -I - "$D/$SRC.c" "$B/m.c" "$2" "$3" <<'EOP'
import sys
s=open(sys.argv[1]).read(); n=s.count(sys.argv[3])
if n!=1: sys.exit("pattern found %d times: %s"%(n,sys.argv[3]))
open(sys.argv[2],'w').write(s.replace(sys.argv[3],sys.argv[4]))
EOP
  cc -std=c11 -w -I"$D" "$T/${SRC}_tests.c" "$B/m.c" -o "$B/m"
  if timeout 60 "$B/m" > "$B/o"; then echo "mutant $1: SURVIVED"; surv=$((surv+1)); else echo "mutant $1: caught, $(tail -1 "$B/o")"; fi; }
# readback and the minimal set
mut rd-whitelist         'if (!sm_rd_ok(r, off)) { r->rblocked++; return SM_NOTREAD; }' 'r->sctlr_ok |= 0;'
mut rd-any-cb            'return disp_place(r) == SM_OK && off == cbpage(r, r->disp_cb) + SM_CB_SCTLR;' 'return disp_place(r) == SM_OK && off >= cbpage(r, 0);'
mut rd-bank-more         'off == cbpage(r, r->disp_cb) + SM_CB_SCTLR;' '(off & ~0xFFFu) == cbpage(r, r->disp_cb);'
mut rd-no-layout         'if ((off & 3u) || !r->layout_ok) return 0;' 'if (off & 3u) return 0; if (!r->n) return off < 0x1000u;'
mut rd-scr0              'if (off == SM_ID0 || off == SM_ID1) return 1;' 'if (off == SM_ID0 || off == SM_ID1 || off == 0u) return 1;'
mut reads-scr0           'r->id0 = rd(io, r, SM_ID0);' 'r->id0 = rd(io, r, SM_ID0); (void)io->rd(io->ctx, 0u);'
mut reads-cbar           'r->sctlr = rd(io, r, s);' 'r->sctlr = rd(io, r, s); (void)io->rd(io->ctx, 0x1000u + 4u * r->disp_cb);'
mut reads-fsr            'r->sctlr = rd(io, r, s);' 'r->sctlr = rd(io, r, s); (void)io->rd(io->ctx, s + 0x58u);'
mut reads-other-sctlr    'r->sctlr = rd(io, r, s);' 'r->sctlr = rd(io, r, s); (void)io->rd(io->ctx, s + 0x1000u);'
mut reads-our-cb         's = cbpage(r, r->disp_cb) + SM_CB_SCTLR;' 's = cbpage(r, r->cb == SM_NOTREAD ? r->disp_cb : r->cb) + SM_CB_SCTLR;'
mut crumb-ignored        'if (!r->nocrumb && !io->step(io->ctx, step, off)) r->nocrumb = 1;' 'if (!r->nocrumb) (void)io->step(io->ctx, step, off);'
mut crumb-no-id1         'if (!crumb(io, r, SM_ST_GR0, SM_ID1)) return 0;' ';'
mut crumb-no-smr         'if (!crumb(io, r, SM_ST_SMR, SM_SMR(0))) return sm_eval(r);' ';'
mut crumb-no-s2cr        'if (!crumb(io, r, SM_ST_S2CR, SM_S2CR(i))) return sm_eval(r);' ';'
mut crumb-s2cr-once      'if (i == 0 || ((r->smr[i] | r->smr[i - 1]) & SM_SMR_VALID))' 'if (i == 0)'
mut crumb-s2cr-no-run    '((r->smr[i] | r->smr[i - 1]) & SM_SMR_VALID)' '(r->smr[i] & SM_SMR_VALID)'
mut crumb-no-sctlr       'if (!crumb(io, r, SM_ST_SCTLR, s)) return sm_eval(r);' ';'
mut crumb-no-table2      'if (!crumb(io, r, SM_ST_TABLE2, SM_SMR(0))) return sm_eval(r); ' ''
mut crumb-write-off      'smr ? SM_SMR(r->e[k].idx) : SM_S2CR(r->e[k].idx)' 'SM_S2CR(r->e[k].idx)'
mut crumb-write-ignored  'sm_u32 res = SM_W_CRUMB, ok = (sm_u32)crumb(' 'sm_u32 res = SM_W_CRUMB, ok = 1u | (sm_u32)crumb('
mut crumb-eval           'if (r->nocrumb) return r->eval = SM_E_CRUMB;' ';'
mut crumb-write-gate     'if (r->nocrumb) return r->wres = SM_W_CRUMB;' ';'
mut no-sms-gate          '(r->id0 & SM_ID0_SMS) && ' ''
mut no-numpage-gate      ' && r->numcb <= r->numpage;' ';'
mut no-s2only-layout     ' && r->nums2cb < r->numcb' ''
mut no-ones-table        'if (r->smr[i] == SM_NOTREAD || r->s2cr[i] == SM_NOTREAD) r->unstable++;' ';'
mut no-second-pass       '!= r->s2cr[i])) r->unstable++;' '== 0x12345u)) r->unstable++;'
mut no-second-pass-smr   'if (rd(io, r, SM_SMR(i)) != r->smr[i] || ((r->smr[i] & SM_SMR_VALID) && rd' 'if (((r->smr[i] & SM_SMR_VALID) && rd'
mut second-pass-all-s2   '((r->smr[i] & SM_SMR_VALID) && rd(io, r, SM_S2CR(i))' '(rd(io, r, SM_S2CR(i))'
mut cb-ignores-window    'cb < r->numcb && cbpage(r, cb) + (1u << r->pg) <= SM_WINDOW' 'cb < r->numcb'
mut cb-ignores-numcb     'cb < r->numcb && cbpage(r, cb)' 'cbpage(r, cb)'
mut eval-no-unstable     'if (r->unstable || r->rblocked) return r->eval = SM_E_UNSTABLE;' ';'
mut eval-no-nosmr        'if (r->sid_cnt[k] == 0) return r->eval = SM_E_NOSMR;' 'if (r->sid_cnt[k] == 0) return r->eval = SM_E_MULTI;'
mut eval-no-multi        'if (r->sid_cnt[k] > 1) return r->eval = SM_E_MULTI;' ';'
mut eval-no-exact        'return r->eval = SM_E_WIDE;' ';'
mut eval-no-type         'return r->eval = SM_E_TYPE;' ';'
mut eval-no-twocb        'return r->eval = SM_E_TWOCB;' ';'
mut eval-no-s2extra      'return r->eval = SM_E_S2EXTRA;' ';'
mut eval-no-range        'return r->eval = SM_E_CBRANGE;' ';'
mut eval-no-s2only       'r->cb < r->nums2cb || ' ''
mut eval-no-notdisp      'if (r->disp_cnt != 1 || r->disp_cb != r->cb) return r->eval = SM_E_NOTDISP;' ';'
mut eval-disp-any-cb     'if (r->disp_cnt != 1 || r->disp_cb != r->cb) return' 'if (r->disp_cnt != 1) return'
mut eval-disp-count      'if (r->disp_cnt != 1 || r->disp_cb != r->cb) return' 'if (r->disp_cb != r->cb) return'
mut eval-disp-m          'if (sm_disp_eval(r) != SM_OK) return SM_E_SCTLR; ' ''
mut eval-va-ignored      'return r->va_ok == 1 ? SM_OK : SM_E_VAUNK;' 'return SM_OK;'
mut eval-va-any          'r->va_ok == 1 ?' 'r->va_ok ?'
mut eval-note-unknown    'SM_N_DISPLAY | SM_N_UNKNOWN' 'SM_N_DISPLAY'
mut eval-note-stall      'r->note |= SM_N_STALL;' ';'
mut eval-note-attr       'r->note |= SM_N_ATTR;' ';'
mut eval-note-users      'users > 3' 'users > 2'
# the write (no mutant for next_free() in put_s2cr: world() before it already fixes the tables, so it cannot differ; it is step 7 of the procedure)
mut uses-last-index      'for (i = from; i + 1 < r->n; i++) if' 'for (i = from; i < r->n; i++) if'
mut no-s2cr-old-gate     'if (SM_S2_TYPE(r->s2cr[i]) & 1u) return r->wres = SM_W_OLDS2;' ';'
mut s2cr-old-bypass-only 'if (SM_S2_TYPE(r->s2cr[i]) & 1u) return' 'if (SM_S2_TYPE(r->s2cr[i]) == 1u) return'
mut s2cr-old-fault-only  'if (SM_S2_TYPE(r->s2cr[i]) & 1u) return' 'if (SM_S2_TYPE(r->s2cr[i]) != 2u) return'
mut free-skips-nonfault  'if (!(r->smr[i] & SM_SMR_VALID)) return i;' 'if (!(r->smr[i] & SM_SMR_VALID) && SM_S2_TYPE(r->s2cr[i]) == 2) return i;'
mut no-skip-count        'r->skip_s2++;' ';'
mut no-exists            'if (r->sid_cnt[0] && r->sid_cnt[1]) return r->wres = SM_W_EXISTS;' ';'
mut no-covfault          'return r->wres = SM_W_COVFAULT;' ';'
mut partial-any-count    'r->sid_cnt[k] != 1 || r->smr[r->sid_idx[k]] != SM_NEW_SMR(sid[k])' 'r->smr[r->sid_idx[k]] != SM_NEW_SMR(sid[k])'
mut partial-any-smr      'r->smr[r->sid_idx[k]] != SM_NEW_SMR(sid[k]) || r->s2cr' 'r->s2cr'
mut partial-any-cb       ' || r->s2cr[r->sid_idx[k]] != r->disp_cb))' '))'
mut partial-overwrites   'if (r->sid_cnt[k]) continue;' ';'
mut no-exists-rescan     'if (v != r->smr[i] && (smr_matches(v, SM_SID_RP) || smr_matches(v, SM_SID_EP))) return r->wres = SM_W_EXISTS;' '(void)v;'
mut no-unstable-gate     'if (r->unstable || r->rblocked) return r->wres = SM_E_UNSTABLE;' ';'
mut no-world             'return !r->nwrites || ours ? SM_W_MOVED : SM_W_FOREIGN;' ';'
mut world-all-s2         '((ours || (r->smr[i] & SM_SMR_VALID)) && rd' '(rd'
mut world-not-ours-s2    '((ours || (r->smr[i] & SM_SMR_VALID)) && rd' '((r->smr[i] & SM_SMR_VALID) && rd'
mut world-ours-s2-only   '((ours || (r->smr[i] & SM_SMR_VALID)) && rd' '(ours && rd'
mut world-smr-only       '|| ((ours || (r->smr[i] & SM_SMR_VALID)) && rd(io, r, SM_S2CR(i)) != r->s2cr[i]))' ')'
mut world-no-sctlr       'if (rd(io, r, cbpage(r, r->wcb) + SM_CB_SCTLR) != r->wsctlr) {' 'if (0) {'
mut s2cr-no-world        'sm_u32 res = world(io, r);
    if (res != SM_OK) return res;
    if (next_free' 'sm_u32 res;
    if (next_free'
mut no-final-check       'return world(io, r);                           /*' 'return SM_OK; /*'
mut disp-whitelist       'if (r->cbmode != SM_CB_DISPLAY) return 0;' ';'
mut wl-smr-any-sid       'v == SM_NEW_SMR(r->e[k].sid);' '(v == SM_NEW_SMR(SM_SID_EP) || v == SM_NEW_SMR(SM_SID_RP));'
mut wl-s2cr-any-old      '(v == r->e[k].s2_old && !(SM_S2_TYPE(v) & 1u))' '(v == r->e[k].s2_old)'
mut wl-s2cr-any-value    '(v == r->e[k].s2_old && !(SM_S2_TYPE(v) & 1u))' '!(SM_S2_TYPE(v) & 1u)'
mut wl-s2cr-fault-only   '(v == r->e[k].s2_old && !(SM_S2_TYPE(v) & 1u))' '(v == r->e[k].s2_old && SM_S2_TYPE(v) == 2)'
mut sid-order            'static const sm_u32 sid[2] = {SM_SID_RP, SM_SID_EP};
    sm_u32 i, k, v' 'static const sm_u32 sid[2] = {SM_SID_EP, SM_SID_RP};
    sm_u32 i, k, v'
mut order-smr-first      'v = put(io, r, k, 0); ' 'v = put(io, r, k, 1); if (v == SM_OK) v = put(io, r, k, 0); '
mut no-s2mid             '&& SM_S2_TYPE(e->s2_mid) != 2) return SM_W_S2TYPE;' '&& 0) return SM_W_S2TYPE;'
mut s2mid-strict         '&& SM_S2_TYPE(e->s2_mid) != 2) return' ') return'
mut s2mid-no-old         '&& e->s2_mid != e->s2_old && SM_S2' '&& SM_S2'
mut no-smr-check         'if (e->smr_new != SM_NEW_SMR(e->sid)) return SM_W_SMR;' ';'
mut no-s2cr-check        'if ((e->s2_new ^ r->wcb) & SM_S2_MASK) return SM_W_S2CR;' ';'
mut s2cr-exact           'if ((e->s2_new ^ r->wcb) & SM_S2_MASK) return' 'if (e->s2_new ^ r->wcb) return'
mut no-rollback          'if (res != SM_OK && (r->e[0].did || r->e[1].did)) rollback(io, r);' ';'
mut rollback-late        '    if (res != SM_OK && (r->e[0].did || r->e[1].did)) rollback(io, r);
    io->crit(io->ctx, 0);' '    io->crit(io->ctx, 0);
    if (res != SM_OK && (r->e[0].did || r->e[1].did)) rollback(io, r);'
mut rb-keeps-smr         'if (e->did & 1u) wr(io, r, SM_SMR(e->idx), e->smr_old);' ';'
mut rb-keeps-s2cr        'wr(io, r, SM_S2CR(e->idx), e->s2_old);' ';'
mut rb-touches-unwritten 'if (!e->did) continue;' 'if (e->idx == SM_NOTREAD) continue;'
mut rb-not-reported      'e->s2_back != e->s2_old) r->notrestored |= 1u << k;' 'e->s2_back != e->s2_old) ;'
mut rb-no-smr-look       'if (!(v & SM_SMR_VALID) || ((e->did & 1u) && v == SM_NEW_SMR(e->sid) && SM_S2_TYPE(e->s2_old) == 2))' 'if (v != 0x12345u)'
mut rb-taken-same-sid    '((e->did & 1u) && v == SM_NEW' '(v == SM_NEW'
mut rb-foreign-valid     '&& v == SM_NEW_SMR(e->sid) && SM_S2_TYPE' '&& SM_S2_TYPE'
mut rb-sticky-old-trans  ' && SM_S2_TYPE(e->s2_old) == 2))
' '))
'
mut rb-sticky-no-fault   '|| ((e->did & 1u) && v == SM_NEW_SMR(e->sid) && SM_S2_TYPE(e->s2_old) == 2))' ')'
mut rb-no-kept           'r->cb_kept = 1;' ';'
mut no-blocked           'if (r->wblocked || r->rblocked) res = SM_W_BLOCKED;' ';'
mut no-wr-null-check     '!io->wr || !sm_wr_ok(r, off, v)' '!sm_wr_ok(r, off, v)'
mut mode-any             'if (cbmode != SM_CB_DISPLAY) return r->wres = SM_W_MODE;' ';'
mut disp-sel-count       'r->disp_cnt != 1 || r->disp_cb == SM_NOTREAD' 'r->disp_cb == SM_NOTREAD'
mut disp-sel-type        'r->disp_cnt != 1 || r->disp_cb == SM_NOTREAD' 'r->disp_cnt != 1'
mut disp-sel-range       'if (r->disp_cb < r->nums2cb || !cbpage_ok(r, r->disp_cb)) return SM_W_DISPCB;' ';'
mut disp-sel-s2only      'r->disp_cb < r->nums2cb || ' ''
mut disp-sel-m           'return (r->sctlr & SM_SCTLR_M) ? SM_W_DISPCB : SM_OK;' 'return SM_OK;'
mut disp-eval-unread     'if (!r->sctlr_ok) return SM_NONE;' ';'
mut disp-sel-stale       'r->sctlr = rd(io, r, cbpage(r, r->disp_cb) + SM_CB_SCTLR);' ';'
mut disp-sel-ignored     'v = sm_disp_eval(r);
    if (v != SM_OK) return r->wres = v;' ';'
mut nt-cbmode            'r->cbmode == SM_CB_DISPLAY && !r->nwrites' '!r->nwrites'
mut nt-writes            '&& !r->nwrites && !r->wblocked' '&& !r->wblocked'
mut nt-blocked           '&& !r->nwrites && !r->wblocked' '&& !r->nwrites'
mut nt-any-result        '(r->wres == SM_W_NODISP || r->wres == SM_W_DISPCB)' '1'
mut wlan-any-start       'have_start && start == 4u' '(void)start, have_start'
mut wlan-no-have         'have_start && start == 4u' '(void)have_start, start == 4u'
mut svc-no-smmu          'if (has(name, n, "smmu", 0) ||' 'if ('
mut svc-no-wlan          'return has(name, n, "qcwlan", 1) ? SM_SVC_WLAN : SM_SVC_NONE;' 'return SM_SVC_NONE;'
# BDF->SID table
SRC=bdf_core
mut bdf-order-ep-first   'for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), 0);            /* Linux order: everything 0, then the entry */
    wr(io, r, BDF_TABLE(BDF_EP_IDX), BDF_EP_VAL);' 'wr(io, r, BDF_TABLE(BDF_EP_IDX), BDF_EP_VAL);
    for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), 0);'
mut bdf-no-zeroing       'for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), 0);' ';'
mut bdf-no-readback      'if (v != wanted(i)) { if' 'if (0) { if'
mut bdf-readback-short   'for (i = 0; i < BDF_N; i++) {
            v =' 'for (i = 0; i < BDF_N - 1; i++) {
            v ='
mut bdf-no-cfg-after     'if (io->rd(io->ctx, BDF_CFG) != r->cfg) res = BD_W_FAIL;' ';'
mut bdf-no-rollback      '        rollback(io, r);' '        ;'
mut bdf-rb-no-write      'for (i = 0; i < BDF_N; i++) wr(io, r, BDF_TABLE(i), r->tab[i]);' ';'
mut bdf-rb-no-check      '!= r->tab[i]) r->notrestored++;' '== 0x12345u) r->notrestored++;'
mut bdf-rb-no-code       'if (r->notrestored) res = BD_W_NOTRESTORED;' ';'
mut bdf-no-gate-after    'if (bdf_clocks(io, r) != SM_OK) res = BD_W_FAIL;' 'if (0) ;'
mut bdf-rb-no-gate1      'r->rolled = 1;
    if (bdf_clocks(io, r) != SM_OK) { r->notrestored = BDF_N + 1u; return; }' 'r->rolled = 1;'
mut bdf-rb-no-gate2      'r->tab[i]);
    if (bdf_clocks(io, r) != SM_OK) { r->notrestored = BDF_N + 1u; return; }' 'r->tab[i]);'
mut bdf-no-apply-gate    'if (e != SM_OK) return e;
    if (hwctl(r)) return BD_E_HWCTL;' 'if (hwctl(r)) return BD_E_HWCTL;'
mut bdf-no-cfg-recheck   'if (io->rd(io->ctx, BDF_CFG) != r->cfg) return BD_W_MOVED;' ';'
mut bdf-no-tab-recheck   '!= r->tab[i]) return BD_W_MOVED;' '== 0x12345u) return BD_W_MOVED;'
mut bdf-no-gate1         'if ((r->verdict = bdf_clocks(io, r)) != SM_OK) return r->verdict;' ';'
mut bdf-no-gate2         'io->step(io->ctx, BD_ST_TABLE);
    if ((r->verdict = alive(io, r)) != SM_OK) return r->verdict;' 'io->step(io->ctx, BD_ST_TABLE);'
mut bdf-hwctl-counts     'if (r->gcc[i] & BDF_CLK_OFF) return' 'if ((r->gcc[i] & BDF_CLK_OFF) && !(r->gcc[i] & 2u)) return'
mut bdf-fsm-counts       'if (r->gcc[i] & BDF_CLK_OFF) return' 'if ((r->gcc[i] & BDF_CLK_OFF) && ((r->gcc[i] >> 28) & 7u) != 2u) return'
mut bdf-three-clocks     'for (i = 3; i < BDF_NGCC; i++) {' 'for (i = 4; i < BDF_NGCC; i++) {'
mut bdf-no-vote          'if (!(r->gcc[i] & 1u) && !((r->gcc[2] >> vote_bit[i]) & 1u)) return BD_E_CLK;' ';'
mut bdf-wrong-vote       '{0, 0, 0, 2, 3, 0, 1}' '{0, 0, 0, 3, 2, 0, 1}'
mut bdf-no-gdsc          '!(r->gcc[0] & 0x80000000u) || ' ''
mut bdf-no-collapse      '(r->gcc[0] & 1u) || ' ''
mut bdf-no-bcr           ' || (r->gcc[1] & 1u)) return' ') return'
mut bdf-no-link          '(r->ltssm & BDF_LTSSM_MASK) == BDF_LTSSM_L0 && r->ltssm != SM_NOTREAD ?' '1 ?'
mut bdf-link-any-state   '(r->ltssm & BDF_LTSSM_MASK)' '(r->ltssm & 0x100u ? 0x111u : 0u)'
mut bdf-no-bypass        'if (r->cfg & BDF_CFG_BYPASS) return r->verdict = BD_E_BYPASS;' ';'
mut bdf-no-ones          'if (r->tab[i] == SM_NOTREAD) return r->verdict = BD_E_ONES;' ';'
mut bdf-no-cfg-ones      'if (r->cfg == SM_NOTREAD) return r->verdict = BD_E_ONES;' ';'
mut bdf-always-writes    'if (r->verdict != BD_V_ZERO && r->verdict != BD_V_OTHER) return r->wres = r->verdict;' ';'
mut bdf-wl-cfg           'off > BDF_TABLE(BDF_N - 1u)' 'off > BDF_CFG'
mut bdf-wl-any           'return v == 0 || v == wanted(i) || v == r->tab[i];' 'return 1;'
mut bdf-wl-dump          '!r->dumped || (off' '(off'
mut bdf-wr-null          '!io->wr || !bdf_wr_ok' '!bdf_wr_ok'
mut bdf-no-save-check    'if (!io->save(io->ctx)) return r->wres = BD_E_NOSAVE;' 'io->save(io->ctx);'
mut bdf-no-save          'if (!io->save(io->ctx)) return r->wres = BD_E_NOSAVE;' ';'
mut bdf-no-hwctl         'if (hwctl(r)) return r->wres = BD_E_HWCTL;' ';'
mut bdf-no-hwctl-fresh   'if (hwctl(r)) return BD_E_HWCTL;' ';'
mut bdf-hwctl-ahb-only   '(r->gcc[3] | r->gcc[5])' '(r->gcc[3])'
mut bdf-hwctl-axi-only   '(r->gcc[3] | r->gcc[5])' '(r->gcc[5])'
mut bdf-nt               'return !r->nwrites && !r->wblocked;' 'return 1;'
echo "SURVIVED: $surv"
[ "$surv" = 0 ]
