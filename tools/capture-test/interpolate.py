# Frame interpolation on captured frames (f1..f6 from unpack in <dir>): interpolate.py <dir> <i> <f> draws the moment f between frames i-1 and i.
import sys, os, struct, subprocess, numpy as np
R=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','picture-test'); sys.path.insert(0,R); os.environ.setdefault('PT_TMP','/tmp/picture-test')
import scenes; scenes.W, scenes.H = 1920, 1296
import picture_test as P
W,H=1920,1296; P.build(); P.ZERO=P.put(np.zeros((1,1,4)))
D=sys.argv[1] if len(sys.argv)>1 else ""
def pic(i): return (np.fromfile(f'{D}/f{i}.picture',np.uint32).reshape(H,W,3)/1023).astype(np.float32)
def mvd(i):
    m=np.fromfile(f'{D}/f{i}.vectors',np.uint32).astype(np.uint16).view(np.float16).astype(np.float32).reshape(H//2,W//2,2).copy(); m[...,0]*=2; m[...,1]*=2160/1296
    return m, np.fromfile(f'{D}/f{i}.depth',np.float32).reshape(H//2,W//2)
def run(i, f, both=True, dil=3.0, extra=0):
    fr=P.Frame(); fr.dil=dil; P.job.clear()
    a,b=pic(i-1),pic(i); m,d=mvd(i); mo,do=mvd(i-1); mp=mvd(i-2)[0] if i>2 else mo
    fr.cur,fr.prev=P.put(P.rgba(b)),P.put(P.rgba(a)); P.BOTH=both
    if both:
        fr.mv,fr.depth,fr.mvp=P.put(mo),P.put(do),P.put(mp); fr.oldflow,_=P.DX.flow(fr,True,interp=True)
    fr.mv,fr.depth,fr.mvp=P.put(m),P.put(d),P.put(mo); fl,_=P.DX.flow(fr,True,interp=True)
    o=P.DX.show(fr,fl,-round(1-f,3),True,True)
    open(P.T+'/job.txt','w').write('\n'.join(P.job)); r=subprocess.run([P.T+'/runner',P.T+'/job.txt',P.T+'/v.spv'],capture_output=True,text=True)
    assert r.returncode==0, r.stderr
    return P.get(o)[...,:3], P.get(fl), a, b, m, d
if __name__=='__main__':
    from PIL import Image
    i=int(sys.argv[2]); f=float(sys.argv[3])
    new,fl,a,b,m,d=run(i,f); old=run(i,f,False)[0]
    s=lambda x:(np.clip(x*1.3,0,1)*255).astype(np.uint8)
    for n,x in (('a',a),('b',b),('new',new),('old',old)): Image.fromarray(s(x)).save(f'{D}/{n}{i}.png')
    print('motion px (cur px): median',np.median(np.abs(m[...,0]*W)),'max',np.abs(m[...,0]*W).max(), 'depth',d.min(),d.max())
