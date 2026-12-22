#!/usr/bin/env python3
"""Сгенерировать assets/fonts/emoji.dfnt (DFNT v1, 12x24, 8bpp alpha).
Содержит эмодзи/пиктограммы BMP и U+1F6xx для GUI Meteorit."""
import struct
from pathlib import Path

CW, CH = 12, 24
GLYPHS = [
    (0x2600, 'sun'), (0x2601, 'cloud'), (0x2605, 'star'), (0x2606, 'star'),
    (0x263A, 'smile'), (0x2639, 'sad'), (0x2665, 'heart'), (0x2666, 'diamond'),
    (0x266A, 'note'), (0x2699, 'gear'), (0x26A0, 'warn'), (0x2705, 'ok'),
    (0x2714, 'ok'), (0x274C, 'cross'), (0x2764, 'heart'), (0x2B50, 'star'),
    (0x1F4BB, 'laptop'), (0x1F5A5, 'pc'), (0x1F4C1, 'folder'),
    (0x1F4C4, 'file'), (0x1F5D1, 'trash'), (0x1F527, 'gear'),
    (0x1F4BE, 'disk'), (0x1F30D, 'net'), (0x1F4DE, 'phone'),
    (0x1F4E7, 'mail'), (0x1F511, 'key'), (0x1F512, 'lock'),
    (0x1F6E0, 'tools'), (0x1F3A8, 'palette'), (0x1F9E9, 'puzzle'),
    (0x1F4CA, 'chart'), (0x1F4C5, 'calendar'), (0x1F550, 'clock'),
    (0x1F507, 'mute'), (0x1F50A, 'sound'), (0x1F50B, 'battery'),
    (0x1F4A1, 'bulb'), (0x1F680, 'rocket'), (0x1F6E1, 'shield'),
]
# add range of faces 1F600..1F64F
for cp in range(0x1F600, 0x1F650):
    GLYPHS.append((cp, 'smile' if cp % 3 else 'sad'))

def draw(kind):
    g = [[0]*CW for _ in range(CH)]
    def rect(x0,y0,x1,y1,v=255):
        for y in range(max(0,y0),min(CH,y1)):
            for x in range(max(0,x0),min(CW,x1)):
                g[y][x]=v
    def line(x0,y0,x1,y1,v=255):
        dx=abs(x1-x0); dy=-abs(y1-y0); sx=1 if x0<x1 else -1; sy=1 if y0<y1 else -1; err=dx+dy
        while True:
            if 0<=x0<CW and 0<=y0<CH: g[y0][x0]=v
            if x0==x1 and y0==y1: break
            e2=2*err
            if e2>=dy: err+=dy; x0+=sx
            if e2<=dx: err+=dx; y0+=sy
    def circle(cx,cy,r,v=255):
        for y in range(CH):
            for x in range(CW):
                dx=x-cx; dy=y-cy
                if dx*dx+dy*dy <= r*r: g[y][x]=v
    if kind in ('smile','sad'):
        circle(6,12,8,255); circle(6,12,6,0)
        rect(3,8,4,11,255); rect(8,8,9,11,255)
        if kind=='smile':
            line(3,15,5,17); line(5,17,8,17); line(8,17,9,15)
        else:
            line(3,18,5,16); line(5,16,8,16); line(8,16,9,18)
    elif kind=='heart':
        circle(4,9,4,255); circle(8,9,4,255)
        for i in range(0,9):
            rect(4-i,13+i,9+i,14+i,255)
        rect(1,13,11,15,255)
    elif kind=='star':
        for y in range(CH):
            for x in range(CW):
                if abs(x-6)+abs(y-12)<=9 and abs(x-6)+abs(y-12)>=6:
                    g[y][x]=255
    elif kind=='folder':
        rect(1,6,11,20,255); rect(2,8,10,19,0); rect(2,9,10,18,255)
        rect(3,5,6,7,255)
    elif kind=='file':
        rect(3,3,9,21,255); rect(4,5,8,20,0)
        for y in (8,11,14,17): rect(5,y,8,y+1,255)
    elif kind=='trash':
        rect(3,6,9,21,255); rect(4,8,8,20,0)
        for x in (4,6,8): rect(x,9,x+1,19,255)
        rect(2,5,10,6,255)
    elif kind=='gear':
        circle(6,12,6,255); circle(6,12,3,0)
        for ang in range(0,8):
            import math
            x=int(6+6*math.cos(ang*math.pi/4)); y=int(12+8*math.sin(ang*math.pi/4))
            rect(x-1,y-1,x+2,y+2,255)
    elif kind=='warn':
        line(6,3,1,20,255); line(6,3,11,20,255); line(1,20,11,20,255)
        rect(6,9,7,16,255); rect(6,18,7,19,255)
    elif kind=='ok':
        line(2,12,5,17,255); line(5,17,10,6,255)
    elif kind=='cross':
        line(3,5,9,19,255); line(9,5,3,19,255)
    elif kind=='laptop':
        rect(1,6,11,16,255); rect(2,7,10,15,0); rect(0,18,12,20,255)
    elif kind=='pc':
        rect(1,4,11,14,255); rect(2,5,10,13,0); rect(3,16,9,18,255)
    elif kind=='disk':
        rect(2,6,10,18,255); rect(3,7,9,12,0); rect(4,9,8,10,255); rect(7,14,8,17,255)
    elif kind=='net':
        circle(6,12,8,255); circle(6,12,6,0); line(1,12,11,12,255); line(6,4,6,20,255)
    elif kind=='sun':
        circle(6,12,4,255)
        for dx,dy in ((6,2),(6,22),(1,12),(11,12),(2,7),(10,7),(2,17),(10,17)):
            rect(dx,dy,dx+1,dy+1,255)
    elif kind=='cloud':
        circle(4,11,3,255); circle(8,11,3,255); circle(6,8,3,255); rect(2,11,10,15,255)
    elif kind=='note':
        rect(7,4,8,17,255); rect(3,17,8,19,255); rect(3,13,4,18,255)
    elif kind=='diamond':
        for y in range(CH):
            for x in range(CW):
                if abs(x-6)+abs(y-12)<=7: g[y][x]=255
    elif kind=='phone':
        rect(3,4,9,20,255); rect(4,6,8,16,0); rect(5,18,7,19,255)
    elif kind=='mail':
        rect(1,7,11,18,255); line(1,7,6,13,0); line(11,7,6,13,0)
    elif kind=='key':
        circle(3,15,2,255); line(4,14,10,6,255); rect(8,6,10,8,255); rect(10,8,11,10,255)
    elif kind=='lock':
        rect(2,11,10,20,255); rect(4,7,8,12,255); rect(5,8,7,12,0); rect(5,14,7,17,255)
    elif kind=='tools':
        line(2,20,9,9,255); line(4,20,11,9,255); rect(8,5,11,8,255)
    elif kind=='palette':
        circle(6,12,8,255); circle(4,9,2,0); circle(8,8,2,0); circle(4,15,2,0)
    elif kind=='puzzle':
        rect(2,6,10,18,255); rect(4,4,8,6,255); rect(4,18,8,20,255)
    elif kind=='chart':
        rect(1,20,11,22,255); rect(2,14,4,20,255); rect(5,9,7,20,255); rect(8,4,10,20,255)
    elif kind=='calendar':
        rect(1,4,11,20,255); rect(2,7,10,19,0); rect(3,8,9,9,255); rect(3,11,9,12,255)
    elif kind=='clock':
        circle(6,12,8,255); circle(6,12,6,0); line(6,8,6,12,255); line(6,12,9,14,255)
    elif kind=='mute':
        rect(2,10,5,14,255); line(5,10,8,7,255); line(5,14,8,17,255); line(9,9,11,15,255)
    elif kind=='sound':
        rect(2,10,5,14,255); line(5,10,8,7,255); line(5,14,8,17,255); rect(9,9,10,15,255)
    elif kind=='battery':
        rect(1,8,11,17,255); rect(2,10,9,15,255); rect(10,10,11,15,0); rect(3,10,7,15,255)
    elif kind=='bulb':
        circle(6,9,4,255); rect(4,13,8,17,255); rect(5,18,7,20,255)
    elif kind=='rocket':
        rect(4,6,8,17,255); line(4,10,2,16,255); line(8,10,10,16,255); rect(4,17,8,20,0)
    elif kind=='shield':
        line(2,5,6,3,255); line(6,3,10,5,255); line(10,5,10,13,255); line(10,13,6,21,255); line(6,21,2,13,255); line(2,13,2,5,255)
    else:
        rect(2,4,10,20,255); rect(3,5,9,19,0); rect(4,8,8,9,255); rect(4,12,8,13,255)
    return bytes(v for row in g for v in row)

seen=set(); ent=[]
for cp,kind in GLYPHS:
    if cp in seen: continue
    seen.add(cp); ent.append((cp, draw(kind)))
ent.sort(key=lambda x:x[0])
out=bytearray(b'DFNT'+bytes([1,CW,CH,8])+struct.pack('<II',len(ent),0))
for cp,bmp in ent:
    out += struct.pack('<I',cp) + bmp
Path('assets/fonts/emoji.dfnt').write_bytes(out)
print('emoji.dfnt', len(out), 'glyphs', len(ent))
