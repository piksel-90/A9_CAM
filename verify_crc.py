import sys,hashlib
from pathlib import Path
p=Path(sys.argv[1]);b=p.read_bytes()
assert len(b)>0 and len(b)%34==0,'Not a CRC block image'
assert 0x11000+len(b)<=0x1cb000,'Image would exceed app partition'
for i in range(0,len(b),34):
    c=0xffff
    for v in b[i:i+32]:
        c^=v<<8
        for _ in range(8): c=((c<<1)^0x8005 if c&0x8000 else c<<1)&0xffff
    assert c==int.from_bytes(b[i+32:i+34],'big'),f'CRC failure at {i:#x}'
print(f'{p.name}: {len(b)} bytes, {len(b)//34} CRC blocks OK, SHA256 {hashlib.sha256(b).hexdigest()}')
