import struct,sys,zlib
code=open(sys.argv[1],'rb').read(); assert len(code)%4==0
body=struct.pack('<II',0,len(code))+code
block=struct.pack('<I',0x80000000|len(body))+body+struct.pack('<I',0xffffffff)
crc=zlib.crc32(code)
head=struct.pack('<7I',6,1,1,0,0,2,crc)+struct.pack('<4I',0,48,0xffffffff,48+len(block))+struct.pack('<I',0)
open(sys.argv[2],'wb').write(head+block); print(len(code),len(head+block))
