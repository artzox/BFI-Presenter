import struct,sys,os
d=sys.argv[1]; out=sys.argv[2]
L=['// Generated from shaders/ by build_mingw.sh (tools/genspv.py) -- do not edit','#pragma once','#include <cstdint>']
for name,f in [('kVertSpv','fullscreen.vert.spv'),('kBfiSpv','bfi.frag.spv'),('kMeasSpv','measure.frag.spv'),
                ('kBfiComp8Spv','bfi8.comp.spv'),('kBfiComp10Spv','bfi10.comp.spv'),('kBfiComp16Spv','bfi16.comp.spv'),('kMeasCompSpv','measure.comp.spv'),('kAplCompSpv','apl.comp.spv'),
                ('kWarpLumaSpv','warp0.comp.spv'),('kWarpDownSpv','warp1.comp.spv'),('kWarpFlowSpv','warp2.comp.spv'),('kWarpSmoothSpv','warp3.comp.spv'),('kWarpCamSpv','warp4.comp.spv'),('kGameFlowSpv','gameflow.comp.spv'),('kMeasFixSpv','measfix.comp.spv'),('kShadeMapSpv','shademap.comp.spv'),
                ('kCrtWarpSpv','crtwarp.comp.spv'),('kCrtPattern0Spv','crtPattern0.spv'),('kCrtPattern1Spv','crtPattern1.spv'),
                ('kCrtSharpenSpv','crtSharpen.spv'),('kCrtSoftenSpv','crtSoften.spv'),('kCrtGrainRawSpv','crtGrainRaw.spv'),('kCrtTailSpv','crtTail.spv'),
                ('kCrtWarp16Spv','crtwarp16.comp.spv'),('kCrtWarp10Spv','crtwarp10.comp.spv'),
                ('kCrtPattern0P1Spv','crtPattern0_p1.spv'),('kCrtPattern1P1Spv','crtPattern1_p1.spv'),('kCrtSharpenP1Spv','crtSharpen_p1.spv'),
                ('kCrtSoftenP1Spv','crtSoften_p1.spv'),('kCrtGrainRawP1Spv','crtGrainRaw_p1.spv'),('kCrtTailP1Spv','crtTail_p1.spv'),
                ('kCrtPattern0P2Spv','crtPattern0_p2.spv'),('kCrtPattern1P2Spv','crtPattern1_p2.spv'),('kCrtSharpenP2Spv','crtSharpen_p2.spv'),
                ('kCrtSoftenP2Spv','crtSoften_p2.spv'),('kCrtGrainRawP2Spv','crtGrainRaw_p2.spv'),('kCrtTailP2Spv','crtTail_p2.spv'),
                ('kCrtPattern0P0H1Spv','crtPattern0_p0h1.spv'),('kCrtPattern1P0H1Spv','crtPattern1_p0h1.spv'),('kCrtSharpenP0H1Spv','crtSharpen_p0h1.spv'),
                ('kCrtSoftenP0H1Spv','crtSoften_p0h1.spv'),('kCrtGrainRawP0H1Spv','crtGrainRaw_p0h1.spv'),('kCrtTailP0H1Spv','crtTail_p0h1.spv'),
                ('kCrtPattern0P0H2Spv','crtPattern0_p0h2.spv'),('kCrtPattern1P0H2Spv','crtPattern1_p0h2.spv'),('kCrtSharpenP0H2Spv','crtSharpen_p0h2.spv'),
                ('kCrtSoftenP0H2Spv','crtSoften_p0h2.spv'),('kCrtGrainRawP0H2Spv','crtGrainRaw_p0h2.spv'),('kCrtTailP0H2Spv','crtTail_p0h2.spv'),
                ('kStillHud0Spv','stillhud0.comp.spv'),('kStillHud1Spv','stillhud1.comp.spv'),('kIpSplat0Spv','ipsplat0.comp.spv'),('kIpSplat1Spv','ipsplat1.comp.spv'),('kIpSplat2Spv','ipsplat2.comp.spv'),('kIpSplat3Spv','ipsplat3.comp.spv'),('kIpPickSpv','ippick.comp.spv'),('kIpCleanSpv','ipclean.comp.spv'),('kIpSoftSpv','ipsoft.comp.spv'),('kIpNearSpv','ipnear.comp.spv'),('kTuneScoreSpv','tunescore.comp.spv'),('kLensLookSpv','lenslook.comp.spv'),('kLensBendSpv','lensbend.comp.spv')]:
    b=open(os.path.join(d,f),'rb').read(); w=struct.unpack('<%dI'%(len(b)//4),b)
    L.append('static const uint32_t %s[] = {'%name)
    for i in range(0,len(w),8): L.append('    '+', '.join('0x%08x'%x for x in w[i:i+8])+',')
    L.append('};')
open(out,'w').write('\n'.join(L)+'\n')
