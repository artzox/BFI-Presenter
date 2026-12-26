# Texture reads per pixel of interpolation from both frames, on captured frames and the same picture in fast turns: cost.py <dir> <presenter.cpp>.
# Reads alone don't tell the time: t17 (1.0.80) read less than t15 and took 2 to 7 ms a flash instead of 1.7, its pixels going different ways in
# one very large shader. What counts is the log's line "frame interpolation's cost at the GPU".
import sys,re,subprocess,os,numpy as np
D=sys.argv[1]; A=sys.argv[2:]; sys.argv=['x',D]; HERE=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,HERE)
T=os.path.join(HERE,'..','..','dx','bfi_presenter.cpp'); keep=open(T,encoding='utf-8').read(); t=open(A[0],encoding='utf-8').read()
a=t.index('static const char kShader[] = R"HLSL('); b=t.index(')HLSL"',a); s=t[a:b]
k=s.index('float4 GameFlow'); s=s[:k]+'static float gCnt = 0.0;\n'+s[k:]
for sig,n in (('float4 GameFlow(','1.0'),('float4 GameFlowRaw(','1.0'),('float4 OldFlow(','1.0'),('float IpDiff(','10.0'),('float3 IpMean(','4.0'),('float3 PicCR(','5.0'),('float4 LayerTexel(','1.0'),('float4 LayerAt(','1.0'),('bool HudAt(','1.0'),('bool Unchanged(','2.0')):
    for m in list(re.finditer(re.escape(sig)+r'[^;{]*\)\s*\{',s))[::-1]: s=s[:m.end()]+' gCnt += %s; '%n+s[m.end():]
PASS='PSIpPick' in s
if PASS:
    s=s.replace('    return IpChoose(uv, size, layer);','    const float4 r = IpChoose(uv, size, layer); return float4(r.xyz, gCnt / 1000.0);',1)
    s=s.replace('    if (p.z > 2.5) return false;\n','    if (p.z > 2.5) return false; gCnt += 1.0;\n',1)
s=s.replace('        gSrcPos = at;\n        return true;','        gSrcPos = at; c = (gCnt / 1000.0).xxx;\n        return true;',1)
try:
    open(T,'w',encoding='utf-8').write(t[:a]+s+t[b:]); import interpolate as X
finally: open(T,'w',encoding='utf-8').write(keep)
P=X.P; X.D=D; names=[]
orig=P.dx_pass
def dp(entry,*a,**k):
    o=orig(entry,*a,**k)
    if entry=='PSIpPick': names.append(o[0])
    return o
P.dx_pass=dp
def go(tag,cur,prev,m,d,mo,do,f=.5):
    fr=P.Frame(); fr.dil=3.0; P.job.clear(); names.clear(); P.BOTH=True; P.DX.small=True
    fr.cur,fr.prev=P.put(P.rgba(cur)),P.put(P.rgba(prev))
    fr.mv,fr.depth,fr.mvp=P.put(mo),P.put(do),P.put(mo); fr.oldflow,_=P.DX.flow(fr,True,interp=True); fr.mv,fr.depth,fr.mvp=P.put(m),P.put(d),P.put(mo); fl,_=P.DX.flow(fr,True,interp=True)
    o=P.DX.show(fr,fl,-round(1-f,3),True,True,layer=P.put(np.zeros((X.H,X.W,4))))
    open(P.T+'/job.txt','w').write('\n'.join(P.job)); q=subprocess.run([P.T+'/runner',P.T+'/job.txt',P.T+'/v.spv'],capture_output=True,text=True); assert q.returncode==0,q.stderr
    c=P.get(o)[...,0]*1000; pk=P.get(names[0])[...,3]*1000 if names else np.zeros((2,2))
    print('%-34s picture %5.0f   search %5.0f (max %4.0f) / 4   = %5.0f per pixel'%(tag,c.mean(),pk.mean(),pk.max(),c.mean()+pk.mean()/4))
for i in (3,6): go('captured %d'%i,X.pic(i),X.pic(i-1),*X.mvd(i),*X.mvd(i-1))
# the captured picture turned by S pixels a frame (4K pixels), with the scene's own depth: motion per point grows with nearness as in a strafe
import cv2
b=X.pic(5); m,d=X.mvd(5); H,W=X.H,X.W; yy,xx=np.mgrid[0:H,0:W].astype(np.float32)
for S in (100,300):
    for kind in ('turn','turn and strafe'):
        n=(d/np.percentile(d,95)).clip(0,1.3); sp=np.full_like(d,S/W) if kind=='turn' else S/W*(.4+.6*n)
        x=(np.linspace(-1,1,W//2)[None]*.41); mm=np.zeros(d.shape+(2,),np.float32); mm[...,0]=sp*(1+x*x); mm[...,1]=sp*.02
        M=cv2.resize(mm,(W,H),interpolation=cv2.INTER_NEAREST); prev=cv2.remap(b,xx-M[...,0]*W,yy-M[...,1]*H,cv2.INTER_LINEAR,borderMode=cv2.BORDER_REFLECT)
        do=cv2.remap(d,(xx-M[...,0]*W)[::2,::2]/2,yy[::2,::2]/2,cv2.INTER_NEAREST,borderMode=cv2.BORDER_REFLECT); go('%s, %d px a frame'%(kind,S),b,prev,mm,d,mm,do)
