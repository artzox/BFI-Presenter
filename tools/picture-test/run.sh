#!/bin/sh
# ./run.sh [scene...] [--pictures] [--save]     needs glslangValidator, g++, python3 (numpy, scipy, Pillow) and a Vulkan driver
cd "$(dirname "$0")"
[ -z "$VK_ICD_FILENAMES" ] && [ -f /usr/share/vulkan/icd.d/lvp_icd.json ] && export VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json
exec python3 picture_test.py "$@"
