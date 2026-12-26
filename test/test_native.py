"""Build vendored libFLAC and verify round trips without any Flutter SDK."""
import hashlib
import math
import os
import pathlib
import random
import struct
import subprocess
import tempfile
import time
import wave

root = pathlib.Path(__file__).resolve().parents[1]
os.chdir(root)
defines = [
    '_POSIX_C_SOURCE=200809L', '_FILE_OFFSET_BITS=64', '_DEFAULT_SOURCE',
    'FLAC__NO_ASM=1', 'FLAC__HAS_OGG=0', 'FLAC__NO_DLL=1',
    'HAVE_FSEEKO=1', 'HAVE_STDINT_H=1', 'HAVE_INTTYPES_H=1',
    'HAVE_LROUND=1', 'HAVE_SYS_PARAM_H=1', 'PACKAGE_VERSION="1.5.0"',
]
sources = ['bitmath','bitreader','bitwriter','cpu','crc','fixed','float',
           'format','lpc','md5','memory','metadata_iterators','metadata_object',
           'stream_decoder','stream_encoder','stream_encoder_framing','window']
def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as file:
        for part in iter(lambda: file.read(65536), b''):
            h.update(part)
    return h.hexdigest()

with tempfile.TemporaryDirectory() as td:
    td = pathlib.Path(td)
    exe = td / 'codec'
    subprocess.run([
        os.environ.get('CC','cc'), '-std=c11','-O2','-DNDEBUG',
        '-fvisibility=hidden', *['-D'+d for d in defines],
        '-Isrc','-Isrc/flac/include','-Isrc/flac/src/libFLAC/include',
        'src/willflac.c', *['src/flac/src/libFLAC/'+s+'.c' for s in sources],
        'test/cli.c','-lm','-o',str(exe),
    ], check=True)
    def call(mode, source, dest, expected=0, declared=None):
        start=time.perf_counter()
        command=[exe,mode,source,dest]
        if declared is not None: command.append(str(declared))
        result=subprocess.run(command,capture_output=True)
        assert result.returncode==expected, (result.returncode,result.stderr)
        return time.perf_counter()-start
    def pair(source):
        encoded=td/'encoded.flac'
        decoded=td/'decoded.wav'
        a=call('encode',source,encoded)
        b=call('decodebounded',encoded,decoded,declared=source.stat().st_size)
        assert digest(source)==digest(decoded)
        print(source.name,source.stat().st_size,encoded.stat().st_size,
              f'encode {a:.3f}s decode {b:.3f}s; exact match')
        encoded.unlink();decoded.unlink()
    # Deterministic generated PCM, including stereo and extrema.
    wav=td/'mono.wav'
    with wave.open(str(wav),'wb') as f:
        f.setparams((1,2,16000,0,'NONE','not compressed'))
        f.writeframes(b''.join(struct.pack('<h',round(12000*math.sin(i/17)))
                             for i in range(16000)))
    pair(wav)
    stereo=td/'stereo.wav'
    with wave.open(str(stereo),'wb') as f:
        f.setparams((2,2,44100,0,'NONE','not compressed'))
        f.writeframes(struct.pack('<hhhhhhhh',-32768,32767,32767,-32768,0,0,-1,1)*2048)
    pair(stereo)
    # Reproduce the iPhone header exactly: FLLR 4044 bytes, PCM at 4096.
    # Deliberately use nonzero filler bytes to catch accidental data loss.
    def riff_chunk(tag, payload):
        return tag + struct.pack('<I', len(payload)) + payload + (b'\xa5' if len(payload)%2 else b'')
    def riff(prefix, samples, suffix=b''):
        body=b'WAVE'+prefix+riff_chunk(b'data',samples)+suffix
        return b'RIFF'+struct.pack('<I',len(body))+body
    fmt=wav.read_bytes()[12:36]
    samples=b''.join(struct.pack('<h',round(14000*math.sin(i/17))) for i in range(111754))
    filler=bytes((i*31)%256 for i in range(4044))
    iphone=td/'iphone.wav'
    iphone.write_bytes(riff(fmt+riff_chunk(b'FLLR',filler),samples))
    assert iphone.stat().st_size==227604 and iphone.read_bytes()[4088:4092]==b'data'
    pair(iphone)
    odd=td/'odd-chunks.wav'
    odd.write_bytes(riff(riff_chunk(b'JUNK',b'abc')+fmt+riff_chunk(b'LIST',b'abcde'),samples))
    pair(odd)
    edge=td/'max-prefix.wav'
    edge.write_bytes(riff(fmt+riff_chunk(b'JUNK',b'x'*(65536-52)),samples))
    assert edge.stat().st_size==65536+len(samples)
    pair(edge)

    # Unsupported cases must retain original and never leave a partial output.
    cases={
        'oversized-prefix':riff(fmt+riff_chunk(b'JUNK',b'x'*65536),samples),
        'duplicate-fmt':riff(fmt+fmt,samples),
        'trailing-chunk':riff(fmt,samples,riff_chunk(b'LIST',b'abc')),
        'missing-pad':riff(fmt+b'JUNK'+struct.pack('<I',3)+b'abc',samples),
        'wrong-bitrate':riff(fmt[:16]+struct.pack('<I',123)+fmt[20:],samples),
        'wrong-riff-size':iphone.read_bytes()[:4]+b'\x00'*4+iphone.read_bytes()[8:],
        'truncated-wav':iphone.read_bytes()[:-2],
    }
    for name,contents in cases.items():
        source=td/(name+'.wav')
        source.write_bytes(contents)
        target=td/'rejected.flac'
        call('encode',source,target,expected=1)
        assert not target.exists() and source.read_bytes()==contents, name
    print('Unsupported WAV layouts rejected without modifying files.')

    # WIL1 wrapper is real FLAC APPLICATION metadata, not a custom container.
    encoded=td/'iphone.flac'; restored=td/'iphone-restored.wav'
    call('encode',iphone,encoded)
    content=encoded.read_bytes()
    assert content[:4]==b'fLaC'
    pos=4; wrapper=None
    while True:
        typ=content[pos]&127; last=content[pos]&128
        size=int.from_bytes(content[pos+1:pos+4],'big')
        if typ==2 and content[pos+4:pos+8]==b'WIL1':
            wrapper=pos
            assert content[pos+8:pos+4+size]==iphone.read_bytes()[:4096]
        pos+=4+size
        if last: break
    assert wrapper is not None
    call('decodebounded',encoded,restored,declared=227604)
    assert restored.read_bytes()==iphone.read_bytes()
    restored.unlink()
    for wrong in (227603,227605,44+len(samples)):
        call('decodebounded',encoded,restored,expected=5,declared=wrong)
        assert not restored.exists()
    modified=bytearray(content)
    modified[wrapper+8+24:wrapper+8+28]=struct.pack('<I',8000)
    altered=td/'altered-wrapper.flac';altered.write_bytes(modified)
    call('decodebounded',altered,restored,expected=5,declared=227604)
    assert not restored.exists()
    modified=bytearray(content)
    modified[wrapper+1:wrapper+4]=(65536+5).to_bytes(3,'big')
    altered.write_bytes(modified)
    call('decodebounded',altered,restored,expected=5,declared=227604)
    assert not restored.exists()
    # Duplicate Will wrapper must not be accepted, even with identical bytes.
    length=int.from_bytes(content[wrapper+1:wrapper+4],'big')
    block=bytearray(content[wrapper:wrapper+4+length]);block[0]&=127
    altered.write_bytes(content[:wrapper]+block+content[wrapper:])
    call('decodebounded',altered,restored,expected=5,declared=227604)
    assert not restored.exists()
    print('iPhone wrapper size/format validation passed.')
    bad=td/'bad.wav';bad.write_bytes(b'invalid')
    dest=td/'out.flac'
    call('encode',bad,dest,1);assert not dest.exists()
    dest.write_bytes(b'preserve')
    call('encode',wav,dest,3);assert dest.read_bytes()==b'preserve'
    dest.unlink()
    call('encode',wav,dest)
    broken=td/'bad.flac';broken.write_bytes(dest.read_bytes()[:-10])
    restored=td/'restored.wav'
    call('decode',broken,restored,5);assert not restored.exists()
    restored.write_bytes(b'preserve')
    call('decode',dest,restored,3);assert restored.read_bytes()==b'preserve'
    restored.unlink()
    for badsize in (wav.stat().st_size-2, wav.stat().st_size+2):
        call('decodebounded',dest,restored,expected=5,declared=badsize)
        assert not restored.exists(), 'Wrong size was accepted'
    call('decodebounded',dest,restored,declared=wav.stat().st_size)
    assert digest(wav)==digest(restored)
    restored.unlink()
    call('decodebounded',broken,restored,expected=5,declared=wav.stat().st_size)
    assert not restored.exists()
    # Optional actual WAV inputs on the command line.
    import sys
    for source in sys.argv[1:]:
        pair(pathlib.Path(source).resolve())
    print('All native tests passed.')
