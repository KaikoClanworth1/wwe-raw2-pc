"""port/Licenses.txt: the licences of what is built into the programs (release.sh ships it). Run again when a library changes."""
import os
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); T = 'xboxrecomp/third_party/'
L = [('xboxrecomp, by sp00nz (the recompiler and the Xbox runtime)', 'https://github.com/sp00nznet/xboxrecomp', 'xboxrecomp/LICENSE'),
     ('glslang', 'https://github.com/KhronosGroup/glslang', T + 'glslang/LICENSE.txt'),
     ('Vulkan Memory Allocator', 'https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator', T + 'VulkanMemoryAllocator/LICENSE.txt'),
     ('volk', 'https://github.com/zeux/volk', T + 'volk/LICENSE.md'),
     ('Vulkan-Headers', 'https://github.com/KhronosGroup/Vulkan-Headers', T + 'Vulkan-Headers/LICENSE.md')]
bar = '=' * 78
o = ['Licences of the software built into WWE RAW 2 for Windows (unofficial port)', '',
     'SDL3.dll has its own file, "SDL3 license.txt". The tools in the folder "build" have theirs beside them: LLVM (build\\llvm\\LICENSE.TXT),',
     'Python (build\\translate\\LICENSE.txt), capstone (build\\translate\\capstone\\LICENSE.txt).',
     'The parts of xboxrecomp that come from xemu (LGPL) are not in these programs.',
     'WWE RAW 2, its code, names and trademarks belong to their owners and are not licensed here.', '']
for n, u, f in L: o += [bar, n, u, bar, '', open(os.path.join(R, f), encoding='utf-8').read().strip(), '']
open(os.path.join(R, 'port', 'Licenses.txt'), 'w', encoding='utf-8', newline='\r\n').write('\n'.join(o))
