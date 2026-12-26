# Texture reads per pixel of the interpolation shader on captured frames, with a HUD layer (empty): cost.py <dir> <presenter.cpp> [f]
# 64 (1.0.80 t15) took 1.7 ms a flash at 4K on an RTX 5080, 213 (t16) 4.5 ms.
import sys,re,subprocess,os,numpy as np
D=sys.argv[1]; A=sys.argv[2:]; sys.argv=['x',D]; HERE=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,HERE)
src=open(A[0],encoding='utf-8').read()
def inst(t):
    a=t.index('static const char kShader[] = R"HLSL('); b=t.index(')HLSL"',a); s=t[a:b]
    s=s.replace('float2 WarpShiftGame(float2 uv)\n{','static float gCnt = 0.0;\nfloat2 WarpShiftGame(float2 uv)\n{',1)
    first=s.index('static float gCnt'); 
    def bump(sig,n):
        nonlocal s
        for m in list(re.finditer(re.escape(sig)+r'[^;{]*\)\s*\{',s))[::-1]: s=s[:m.end()]+' gCnt += %s; '%n+s[m.end():]
    # GameFlow is defined before: declare the counter at the very top
    s=s.replace('static float gCnt = 0.0;\n','',1); k=s.index('float4 GameFlow'); s=s[:k]+'static float gCnt = 0.0;\n'+s[k:]
    for sig,n in (('float4 GameFlow(','1.0'),('float4 GameFlowRaw(','1.0'),('float4 OldFlow(','1.0'),('float IpDiff(','10.0'),('float3 IpMean(','4.0'),('float3 PicCR(','5.0'),('float4 LayerTexel(','1.0'),('float4 LayerAt(','1.0'),('bool HudSeen(','1.0')): bump(sig,n)
    s=s.replace('        gSrcPos = at;\n        return true;','        gSrcPos = at; c = float3(gCnt / 1000.0, gCnt / 1000.0, gCnt / 1000.0);\n        return true;',1)
    return t[:a]+s+t[b:]
T=os.path.join(HERE,'..','..','dx','bfi_presenter.cpp'); keep=open(T,encoding='utf-8').read()
try:
    open(T,'w',encoding='utf-8').write(inst(src)); import interpolate as X
finally: open(T,'w',encoding='utf-8').write(keep)
P=X.P; X.D=D; f=float(A[1]) if len(A)>1 else .5; r=[]
for i in (3,5,6):
    fr=P.Frame(); fr.dil=3.0; P.job.clear(); P.BOTH=True; P.DX.small=True
    m,d=X.mvd(i); mo,do=X.mvd(i-1); fr.cur,fr.prev=P.put(P.rgba(X.pic(i))),P.put(P.rgba(X.pic(i-1)))
    fr.mv,fr.depth,fr.mvp=P.put(mo),P.put(do),P.put(mo); fr.oldflow,_=P.DX.flow(fr,True,interp=True); fr.mv,fr.depth,fr.mvp=P.put(m),P.put(d),P.put(mo); fl,_=P.DX.flow(fr,True,interp=True)
    o=P.DX.show(fr,fl,-round(1-f,3),True,True,layer=P.put(np.zeros((X.H,X.W,4))))
    open(P.T+'/job.txt','w').write('\n'.join(P.job)); q=subprocess.run([P.T+'/runner',P.T+'/job.txt',P.T+'/v.spv'],capture_output=True,text=True); assert q.returncode==0,q.stderr
    c=P.get(o)[...,0]*1000; r.append(c); print(i,'reads per pixel: mean %.0f  median %.0f  90%% %.0f  max %.0f  over 100: %.0f%%'%(c.mean(),np.median(c),np.percentile(c,90),c.max(),(c>100).mean()*100))
print('ALL %.0f'%np.mean(r))
