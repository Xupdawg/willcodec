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
