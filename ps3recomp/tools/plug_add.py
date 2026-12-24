"""plug_add.py <EBOOT.elf> <spu/wwsplug> -- adds the function starts behind filler (br/bi; lnop|nop; code) to the lifted WWS plugins, without touching the rest"""
import sys,os,re,struct
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__)))
import plug_lift as P, spu_lifter as L, spu_regcache as RC
from spu_disasm import disassemble_spu
D=sys.argv[2]+'/'
eb=open(sys.argv[1],'rb').read()
B=P.find_blobs(eb); rd=lambda n:open(D+n,newline='').read()
src,hdr,rc=rd('spu_recomp.c'),rd('spu_recomp.h'),rd('spu_recomp_rc.c'); nl='\r\n' if '\r\n' in src else '\n'
tab=re.findall(r'    \{ 0x([0-9A-F]+)u, 0x([0-9A-F]+)u, (\d+), 0x([0-9A-F]+), (\w+), (\w+) \},',src)
new=[];bod=[];bodrc=[];decl=[];pf=[]
for k,b in enumerate(B):
    S={int(o,16) for h,o,bb,l,_,_ in tab if int(bb)==k}; raw=eb[b['file']:b['file']+b['size']]; dend=b['size']-16
    allins=[i for i in disassemble_spu(raw,0) if i.addr<dend]; by={i.addr:i for i in allins}; A=set()
    for i in allins:
        if i.addr<0x30 or i.mnemonic not in('bi','br'): continue
        a=i.addr+4
        while a in by and by[a].mnemonic in('lnop','nop'): a+=4
        if a in by and a not in S and by[a].mnemonic not in('.word','stop','stopd'): A.add(a)
    if not A: continue
    allS=sorted(S|A); bounds=list(zip(allS,allS[1:]+[dend]))
    lf=L.SPULifter(prefix=f'wwsplug{k:02d}_'); lf.reloc=True
    lf.bi_r0_jump=L.compute_bi_r0_jumps(allins,bounds); lf.link_return=L.compute_link_returns(allins,bounds); lf.func_starts=set(allS)
    for s,e in bounds:
        if s not in A: continue
        for i in allins:
            if s<=i.addr<e:
                t=L.SPULifter._branch_target(i)
                if t is not None and not(s<=t<e) and t not in lf.func_starts and i.mnemonic not in('hbrr','hbra','hbr'): sys.exit('target %X of %d:%X is no start'%(t,k,i.addr))
        lf.lift_function(allins,s,e)
    body=lf.emit_source('spu_recomp.h').split('\n'); cut=body.index('/* Function table */'); p=0
    while not body[p].startswith('void '): p+=1
    txt='\n'.join(body[p:cut]); 
    assert not lf.unsupported,lf.unsupported
    txt=re.sub(r'/\* Indirect-dispatch stubs.*','',txt,flags=re.S)   # these functions exist already
    r,n=RC.xform_file(txt); ren=lambda t:re.sub(r'\b(wwsplug\d\d)_spu_func_',r'\1_rc_spu_func_',t)
    bod.append(txt.replace('SPU_XFER(','SPU_PLUG_XFER(')); bodrc.append(ren(r).replace('SPU_XFER(','SPU_PLUG_XFER('))
    for s,e in bounds:
        if s not in A: continue
        n=f'wwsplug{k:02d}_spu_func_{s:08X}'; decl+=[f'void {n}(spu_context* ctx);',f'void {ren(n)}(spu_context* ctx);']
        new.append((P.fnv32(raw[s:s+32]),s,k,min(e-s,0x800),n,ren(n))); pf.append(struct.unpack('<I',raw[s:s+4])[0])
        print(k,hex(s),hex(e-s))
print(len(new),'new entries')
rows=[(int(h,16),int(o,16),int(b),int(l,16),f,g) for h,o,b,l,f,g in tab]
assert [r[0] for r in rows]==sorted(r[0] for r in rows)
rows=sorted(rows+new,key=lambda r:(r[0],r[2],r[1]))
m=re.search(r'static const spu_plug_entry s_plug_tab\[\d+\] = \{.*?\n\};',src,re.S)
src=src[:m.start()]+f'static const spu_plug_entry s_plug_tab[{len(rows)}] = {{\n'+'\n'.join(f'    {{ 0x{h:08X}u, 0x{o:X}u, {b}, 0x{l:X}, {f}, {g} }},' for h,o,b,l,f,g in rows)+'\n};'+src[m.end():]
m=re.search(r'(static const uint32_t s_plug_pf\[2048\] = \{)(.*?)(\};)',src,re.S); w=[int(x,16) for x in re.findall(r'0x([0-9A-F]+)u',m.group(2))]; assert len(w)==2048
for x in pf: b=((x*0x9E3779B1)&0xFFFFFFFF)>>16; w[b>>5]|=1<<(b&31)
src=src[:m.start()]+m.group(1)+'\n'+''.join('    '+','.join(f'0x{x:08X}u' for x in w[i:i+16])+',\n' for i in range(0,2048,16))+m.group(3)+src[m.end():]
c=src.index('/* ---- blob images (verification) ---- */'); mark='/* ---- relay 5: function starts behind filler instructions (plug_add.py) ---- */\n'
src=src[:c]+mark+'\n'.join(bod)+'\n'+src[c:]
rc=rc.rstrip()+'\n'+mark+'\n'.join(bodrc)+'\n'
hdr=hdr.replace('void wwsplug00_spu_func_00000030(spu_context* ctx);','\n'.join(decl)+'\nvoid wwsplug00_spu_func_00000030(spu_context* ctx);',1); assert decl[0] in hdr
for n,t in(('spu_recomp.c',src),('spu_recomp.h',hdr),('spu_recomp_rc.c',rc)): open(D+n,'w',newline='').write(t.replace('\r\n','\n').replace('\n',nl))
