import random,sys
seed=int(sys.argv[1]); R=random.Random(seed)
G=[f'${i}' for i in list(range(2,24))+[24,25]]   # free registers; $26 loop counters $27 $30 buffer $28
FS=[f'$f{i}' for i in range(0,8)]; FD=[f'$f{i}' for i in range(8,18)]; FX=[f'$f{i}' for i in range(20,24)]
MIX=['$f24','$f25']
o=[]; lab=[0]
def L(): lab[0]+=1; return f'.L{lab[0]}'
def g(): return R.choice(G+['$zero']) if R.random()<.95 else '$zero'
def gd(): return R.choice(G)
def one():
    k=R.randrange(100)
    if k<22: return f'{R.choice(["addu","subu","and","or","xor","nor","slt","sltu","mul","movz","movn","sllv","srlv","srav","rotrv"])} {gd()},{g()},{g()}'
    if k<32: return f'{R.choice(["addiu","slti","sltiu"])} {gd()},{g()},{R.randrange(-32768,32768)}'
    if k<38: return f'{R.choice(["andi","ori","xori"])} {gd()},{g()},{R.randrange(65536)}'
    if k<44: return f'{R.choice(["sll","srl","sra","rotr"])} {gd()},{g()},{R.randrange(32)}'
    if k<46: return f'lui {gd()},{R.randrange(65536)}'
    if k<50:
        p=R.randrange(32); s=R.randrange(1,33-p); return f'{R.choice(["ext","ins"])} {gd()},{g()},{p},{s}'
    if k<53: return f'{R.choice(["seb","seh","wsbh","clz","clo"])} {gd()},{g()}'
    if k<57: return f'{R.choice(["mult","multu","madd","maddu","msub","msubu"])} {g()},{g()}'
    if k<59: 
        r=gd(); return f'ori {r},{r},1;{R.choice(["div","divu"])} $zero,{g()},{r}'
    if k<61: return f'{R.choice(["mfhi","mflo"])} {gd()}'
    if k<62: return f'{R.choice(["mthi","mtlo"])} {gd()}'
    if k<68: 
        op=R.choice(["lw","lh","lhu","lb","lbu","lwl","lwr"]); a=4 if op=="lw" else 2 if op[:2]=="lh" else 1
        return f'{op} {gd()},{R.randrange(0,2000)//a*a}($28)'
    if k<74:
        op=R.choice(["sw","sh","sb","swl","swr"]); a=4 if op=="sw" else 2 if op=="sh" else 1
        return f'{op} {g()},{R.randrange(0,2000)//a*a}($28)'
    if k<75: 
        r=gd(); x=R.randrange(0,2000); a,b=(f'lwl {r},{x+3}($28)',f'lwr {r},{x}($28)'); 
        return R.choice([f'{a};{b}',f'{b};{a}'])
    if k<76:
        r=gd(); x=R.randrange(0,2000); return f'swl {r},{x+3}($28);swr {r},{x}($28)'
    if k<82: return f'{R.choice(["add.s","sub.s","mul.s","div.s"])} {R.choice(FS)},{R.choice(FS)},{R.choice(FS)}'
    if k<87: return f'{R.choice(["add.d","sub.d","mul.d","div.d"])} {R.choice(FD)},{R.choice(FD)},{R.choice(FD)}'
    if k<89: return R.choice([f'{R.choice(["abs.s","neg.s","mov.s","sqrt.s"])} {R.choice(FS)},{R.choice(FS)}',f'{R.choice(["abs.d","neg.d","mov.d","sqrt.d"])} {R.choice(FD)},{R.choice(FD)}'])
    if k<91: return R.choice([f'cvt.s.d {R.choice(FS)},{R.choice(FD)}',f'cvt.d.s {R.choice(FD)},{R.choice(FS)}',f'cvt.s.w {R.choice(FS)},{R.choice(MIX)}',f'cvt.d.w {R.choice(FD)},{R.choice(MIX)}',f'cvt.d.l {R.choice(FD)},{R.choice(FX)}'])
    if k<93: return f'{R.choice(["trunc","round","ceil","floor","cvt"])}.w.{R.choice("sd")} '.replace('X','')+'@'
    if k<95: return R.choice([f'mtc1 {g()},{R.choice(MIX+FX)}',f'mthc1 {g()},{R.choice(FX)}',f'mfc1 {gd()},{R.choice(FX+MIX)}',f'mfhc1 {gd()},{R.choice(FX)}'])
    if k<97: 
        t=R.choice('sd'); F=FS if t=='s' else FD
        return f'c.{R.choice(["un","eq","ueq","olt","ult","ole","ule","lt","le"])}.{t} $fcc{R.choice([0,0,1])},{R.choice(F)},{R.choice(F)}'
    if k<98: return f'{R.choice(["movt","movf"])} {gd()},{g()},$fcc{R.choice([0,1])}'
    t=R.choice('sd'); F=FS if t=='s' else FD
    if k<99: return f'{R.choice(["madd","msub","nmadd","nmsub"])}.{t} {R.choice(F)},{R.choice(F)},{R.choice(F)},{R.choice(F)}'
    return R.choice([f'{"lwc1" if t=="s" else "ldc1"} {R.choice(F)},{R.randrange(0,250)*8+2048}($28)',f'{"swc1" if t=="s" else "sdc1"} {R.choice(F)},{R.randrange(0,250)*8+2048}($28)'])
def ins():
    s=one()
    if s.endswith('@'):
        s=s[:-1]; t=s.strip()[-1]; s+=f'{R.choice(MIX)},{R.choice(FS if t=="s" else FD)}'
    for x in s.split(';'): o.append('  '+x)
def delay():
    while True:
        s=one()
        if ';' in s or s.endswith('@') or 'div ' in s: continue
        o.append('  '+s); return
def cond(t):
    k=R.randrange(9); lk='l' if R.random()<.15 else ''
    if k<2: return f'beq{lk} {g()},{g()},{t}'
    if k<4: return f'bne{lk} {g()},{g()},{t}'
    if k<8: return f'{R.choice(["blez","bgtz","bltz","bgez"])}{lk} {g()},{t}'
    return f'{R.choice(["bc1t","bc1f"])}{lk} $fcc{R.choice([0,1])},{t}'
fn=0
def body(d,calls=True):
    for _ in range(R.randrange(2,7)):
        k=R.random()
        if k<.5 or d>3:
            for _ in range(R.randrange(1,8)): ins()
        elif k<.72:
            a=L(); o.append('  '+cond(a)); delay(); body(d+1,calls)
            if R.random()<.5:
                b=L(); o.append(f'  b {b}'); delay(); o.append(a+':'); body(d+1,calls); o.append(b+':')
            else: o.append(a+':')
        elif k<.9 and d<3:
            c='$26' if d==1 else '$27' if d==2 else '$30'
            a=L(); 
            if d==0: continue
            n=R.randrange(1,9); o.append(f'  li {c},{n}')
            if R.random()<.5:
                m=L(); o.append(f'  b {m}'); o.append('  nop'); o.append(a+':'); body(d+1,calls and d<2); o.append(m+':'); ins(); o.append(f'  bgtz {c},{a}'); o.append(f'  addiu {c},{c},-1')
            else:
                o.append(a+':'); body(d+1,calls and d<2); o.append(f'  addiu {c},{c},-1'); o.append(f'  bnez {c},{a}'); delay()
        elif calls:
            o.append(f'  jal f{R.randrange(3)}'); delay()
o+=['.set noreorder','.set noat','.set nomacro','.text','.globl __start','__start:','  lui $28,0x80','  li $29,0' ]
for r in G: o+=[f'  lui {r},{R.choice([0,0xffff,0x7fff,0x8000,R.randrange(65536)])}',f'  ori {r},{r},{R.choice([0,1,0xffff,R.randrange(65536)])}']
for i,f in enumerate(FS): o+=[f'  li $2,{R.randrange(-1000,1000)}',f'  mtc1 $2,{f}',f'  cvt.s.w {f},{f}']
for i,f in enumerate(FD): o+=[f'  li $2,{R.randrange(-30000,30000)}',f'  mtc1 $2,{f}',f'  cvt.d.w {f},{f}']
for i,f in enumerate(FX+MIX): o+=[f'  mtc1 $3,{f}',f'  mthc1 $4,{f}']
o+=['  li $30,400','top:']; body(1)
o+=['  addiu $30,$30,-1','  bnez $30,top','  nop','  b done','  nop']
for f in range(3):
    o.append(f'f{f}:'); body(3,False); o+=['  jr $31']; delay()
o.append('done:')
for i,r in enumerate(G+['$31']): o.append(f'  sw {r},{0x1800+4*i}($28)')
for i,f in enumerate(FS): o.append(f'  swc1 {f},{0x1900+4*i}($28)')
for i,f in enumerate(FD+FX): o.append(f'  sdc1 {f},{0x1a00+8*i}($28)')
o.append('  swc1 $f24,0x1980($28);  swc1 $f25,0x1984($28)')
o+=['  mfhi $2;sw $2,0x1c00($28);mflo $2;sw $2,0x1c04($28)','  cfc1 $2,$31;sw $2,0x1c08($28)']
o+=['  move $5,$28','  li $4,1','  li $6,0x2000','  li $2,4004','  syscall','  li $4,0','  li $2,4001','  syscall','.data','.space 8192']
print('\n'.join(o).replace(';','\n'))
