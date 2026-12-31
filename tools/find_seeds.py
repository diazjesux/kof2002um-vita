# candidatos a funcion que el recompilador no tomo: apuntados desde datos o como inmediato, alineados a 16
import struct,re,sys,subprocess
d=open(sys.argv[1],'rb').read(); ft=open(sys.argv[2]).read()
known=set(int(x,16) for x in re.findall(r'\bf_([0-9a-f]+)',ft))
pe=struct.unpack_from('<I',d,0x3c)[0]; n=struct.unpack_from('<H',d,pe+6)[0]; o=pe+24+struct.unpack_from('<H',d,pe+20)[0]
S={}
for i in range(n):
    s=d[o+40*i:o+40*i+40]; vs,va,rs,ro=struct.unpack_from('<IIII',s,8); S[s[:8].rstrip(b'\0').decode()]=(0x400000+va,d[ro:ro+min(vs,rs)])
T,tx=S['.text']; end=T+len(tx)
c={}
for nm in ('.rdata','.data'):
    a,b=S[nm]
    for off in range(0,len(b)-3,4):
        v=struct.unpack_from('<I',b,off)[0]
        if T<=v<end: c.setdefault(v,[]).append('%s:%x'%(nm,a+off))
for off in range(0,len(tx)-4):          # inmediatos de push/mov y mov [mem],imm
    v=struct.unpack_from('<I',tx,off)[0]
    if T<=v<end and v%16==0:
        p=tx[max(0,off-10):off]
        if p[-1:]==b'\x68' or (p and 0xb8<=p[-1]<=0xbf) or p[-6:-4]==b'\xc7\x05' or re.search(rb'\xc7[\x00-\x07\x40-\x47\x80-\x87].{0,5}$',p,re.S): c.setdefault(v,[]).append('.text:%x'%(T+off))
PRO=re.compile(rb'^(\x55\x8b\xec|\x53\x8b\xdc|\x56|\x57|\x53|\x51|\x55|\x83\xec|\x81\xec|\xa1|\x8b[\x44\x4c\x54\x0d\x15\x35\xc1\x01\x41\x49]|\xb8|\x6a|\x68|\xe8|\xe9|\x33\xc0|\xc7\x05|\xc6\x05|\x80\x3d|\x83\x3d|\x0f[\xb6\xb7\xbe\xbf\x10]|\xf3\x0f|\xff\x35|\x66[\xa1\x8b\xc7\xff\x83]|\x8d|\xc3|\xc2|\xd9|\xb0|\x32\xc0|\xfe\x05|\xff\x05|\xff\x25|\xff\x0d)',re.S)
for v in sorted(c):
    if v in known or v%16: continue
    x=tx[v-T:v-T+8]; prev=tx[v-T-4:v-T]
    print('%x %s prev %s  pro=%d  %s'%(v,x.hex(),prev.hex(),bool(PRO.match(x)),' '.join(c[v][:3])))
