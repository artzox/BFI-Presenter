#!/usr/bin/env python3
# Cuts the settings code (Settings .. SaveSettings) out of the DX add-on and the Vulkan layer, so ini_test.cpp runs the real code.
import re, subprocess, sys
root, out = sys.argv[1], sys.argv[2]
rev = sys.argv[3] if len(sys.argv) > 3 else None
def src(p): return subprocess.check_output(['git','-C',root,'show',rev+':'+p]).decode() if rev else open(root+'/'+p, encoding='utf-8').read()
s = src('dx/bfi_presenter.cpp')
open(out+'/dx_settings.inc','w').write(s[s.index('struct Settings\n{'):s.index('// ---------------------------------------------------------------- status (overlay)')])
s = src('vulkan/bfi_presenter_vk.cpp')
a = s.index('static std::map<std::string, std::string> ReadIni()')
open(out+'/vk_settings.inc','w').write(s[a:s.index('// ---------------------------------------------------------------- status (overlay)')])
