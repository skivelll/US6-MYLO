"""Generate fixed-point horizontal offsets from measured luma profiles. No photo pixels embedded."""
import json
import sys
from pathlib import Path
import math

folder = Path(sys.argv[1])
profile = json.loads((folder/'column_profile.json').read_text())
assert profile['width']==2560
# Match this camera's exact JPEG tables and sampling. Reject any other encoding.
sample = (folder/'MYLO_000026.JPG').read_bytes()
assert sample[20:22]==b'\xff\xdb' and sample[609:611]==b'\xff\xda'
header = sample[20:623]
indices = (0,1,5,6,14,15,27,28)
def coefficients():
    for start in range(0,2560,8):
        values = [0.7*w+0.3*d for w,d in zip(profile['wall'][start:start+8],profile['dark'][start:start+8])]
        for u,k in enumerate(indices):
            # Rows of each 8x8 correction block are identical; all vertical AC terms vanish.
            scale = (math.sqrt(2) if u else 1)/header[5+k]
            c = sum(v*math.cos((2*x+1)*u*math.pi/16) for x,v in enumerate(values))
            yield round(256*scale*c)
def array(kind,name,data):
    values = list(data)
    return f'inline constexpr {kind} {name}[]={{\n'+''.join(
        '    '+','.join(map(str,values[i:i+16]))+',\n' for i in range(0,len(values),16))+'};\n'
text = '#pragma once\n#include <cstdint>\nnamespace mylo::bands {\n'
text += array('uint8_t','layout',header)
text += array('int16_t','offset_q8',coefficients())
Path('firmware/column_model.hpp').write_text(text+'}\n',encoding='ascii')
