#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "willflac.h"
#include <FLAC/stream_encoder.h>
#include <FLAC/stream_decoder.h>
#include <FLAC/metadata.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK_FRAMES 4096u
#define MAX_CHANNELS 2u
#define MAX_DATA_BYTES (UINT32_MAX-36u)
#define MAX_WAV_PREFIX 65536u
#define MAX_FLAC_METADATA (128u*1024u)
#define WRAPPER_ID "WIL1"

static uint16_t le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0]|((uint16_t)p[1]<<8));
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static void put16(uint8_t *p,uint16_t x) {p[0]=(uint8_t)x;p[1]=(uint8_t)(x>>8);}
static void put32(uint8_t *p,uint32_t x) {for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(x>>(8*i));}

static int wav_header(uint8_t h[44],uint32_t rate,unsigned channels,uint64_t frames) {
    if(!rate||channels<1||channels>MAX_CHANNELS||!frames||
       rate>UINT32_MAX/(2*channels)||frames>MAX_DATA_BYTES/(2*channels))return 0;
    const uint32_t size=(uint32_t)(frames*2*channels);
    memset(h,0,44);
    memcpy(h,"RIFF",4);put32(h+4,size+36);memcpy(h+8,"WAVEfmt ",8);
    put32(h+16,16);put16(h+20,1);put16(h+22,(uint16_t)channels);
    put32(h+24,rate);put32(h+28,rate*2*channels);
    put16(h+32,(uint16_t)(2*channels));put16(h+34,16);
    memcpy(h+36,"data",4);put32(h+40,size);
    return 1;
}

/* A bounded RIFF/WAVE prefix with a single PCM fmt and terminal data chunk.
 * Unknown ancillary chunks (including padding) are preserved verbatim.
 * Unsupported formats, oversized prefixes and trailing chunks fall back.
 */
typedef struct {
    uint32_t rate;
    unsigned channels;
    size_t prefix_bytes;
    uint64_t frames;
} wav_info;

static int parse_wav_prefix(const uint8_t *h,size_t n,uint64_t file_size,wav_info *w) {
    if(n<44||file_size<44||memcmp(h,"RIFF",4)||memcmp(h+8,"WAVE",4)||
       (uint64_t)le32(h+4)+8u!=file_size)return 0;
    const uint8_t *fmt=NULL;
    for(size_t pos=12;pos+8<=n;){
        uint32_t size=le32(h+pos+4);
        size_t body=pos+8;
        if(!memcmp(h+pos,"data",4)){
            uint8_t canonical[44];
            if(!fmt||!size||body>MAX_WAV_PREFIX||
               (uint64_t)body+size!=file_size)return 0;
            unsigned channels=le16(fmt+2);
            uint32_t rate=le32(fmt+4);
            if(channels<1||channels>MAX_CHANNELS||size%(2*channels))return 0;
            uint64_t frames=size/(2*channels);
            if(!wav_header(canonical,rate,channels,frames)||
               memcmp(fmt,canonical+20,16))return 0;
            *w=(wav_info){rate,channels,body,frames};
            return 1;
        }
        uint64_t next=(uint64_t)body+size+(size&1u);
        if(next>n)return 0;
        if(!memcmp(h+pos,"fmt ",4)){
            if(fmt||size!=16)return 0;
            fmt=h+body;
        }
        pos=(size_t)next;
    }
    return 0;
}

/* Standard FLAC APPLICATION metadata stores the original WAV prefix for
 * noncanonical files. Inspect it with a fixed cap before invoking libFLAC,
 * which can otherwise allocate an arbitrary application payload.
 */
static int read_wrapper(FILE *in,uint8_t **prefix,size_t *prefix_bytes) {
    struct stat st;
    uint8_t h[4],id[4];
    if(fstat(fileno(in),&st)||!S_ISREG(st.st_mode)||st.st_size<42||
       fread(h,1,4,in)!=4||memcmp(h,"fLaC",4))return 0;
    uint64_t pos=4, length=(uint64_t)st.st_size;
    for(unsigned blocks=0;blocks<256;++blocks){
        if(length-pos<4||fread(h,1,4,in)!=4)return 0;
        unsigned type=h[0]&127u, last=h[0]&128u;
        uint32_t size=((uint32_t)h[1]<<16)|((uint32_t)h[2]<<8)|h[3];
        pos+=4;
        if(size>length-pos||pos+size>MAX_FLAC_METADATA||
           (blocks==0&&(type!=0||size!=34))||
           (blocks!=0&&type==0)||type==127)return 0;
        if(type==FLAC__METADATA_TYPE_APPLICATION){
            if(size<4||fread(id,1,4,in)!=4)return 0;
            if(!memcmp(id,WRAPPER_ID,4)){
                if(*prefix||size-4<44||size-4>MAX_WAV_PREFIX)return 0;
                *prefix_bytes=size-4;
                *prefix=malloc(*prefix_bytes);
                if(!*prefix||fread(*prefix,1,*prefix_bytes,in)!=*prefix_bytes)return 0;
            }
        }
        pos+=size;
        if(last)return pos<length&&fseeko(in,0,SEEK_SET)==0;
        if(fseeko(in,(off_t)pos,SEEK_SET)!=0)return 0;
    }
    return 0;
}

static FILE *new_output(const char *path) {
    int fd=open(path,O_CREAT|O_EXCL|O_RDWR,0600);
    if(fd<0)return NULL;
    FILE *f=fdopen(fd,"w+b");
    if(!f){close(fd);unlink(path);}
    return f;
}
static int close_output(FILE *f) {
    int okay=fflush(f)==0 && fsync(fileno(f))==0;
    if(fclose(f)!=0)okay=0;
    return okay;
}

static FLAC__StreamEncoderWriteStatus enc_write(const FLAC__StreamEncoder *e,
    const FLAC__byte buffer[],size_t bytes,uint32_t samples,uint32_t frame,void *v) {
    (void)e;(void)samples;(void)frame;
    return fwrite(buffer,1,bytes,(FILE*)v)==bytes?FLAC__STREAM_ENCODER_WRITE_STATUS_OK:
        FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
}
static FLAC__StreamEncoderSeekStatus enc_seek(const FLAC__StreamEncoder *e,FLAC__uint64 off,void *v) {
    (void)e;
    return off<=INT64_MAX && fseeko(v,(off_t)off,SEEK_SET)==0?
        FLAC__STREAM_ENCODER_SEEK_STATUS_OK:FLAC__STREAM_ENCODER_SEEK_STATUS_ERROR;
}
static FLAC__StreamEncoderTellStatus enc_tell(const FLAC__StreamEncoder *e,FLAC__uint64 *off,void *v) {
    (void)e; off_t n=ftello(v);
    if(n<0)return FLAC__STREAM_ENCODER_TELL_STATUS_ERROR;
    *off=(FLAC__uint64)n;return FLAC__STREAM_ENCODER_TELL_STATUS_OK;
}

int willflac_encode(const char *input,const char *output) {
    int status=WILLFLAC_INPUT_IO, initialized=0;
    FILE *in=NULL,*out=NULL;
    FLAC__StreamEncoder *enc=NULL;
    uint8_t *prefix=NULL,canonical[44],raw[BLOCK_FRAMES*MAX_CHANNELS*2];
    FLAC__StreamMetadata *wrapper=NULL;
    FLAC__StreamMetadata *blocks[1]={NULL};
    FLAC__int32 pcm[BLOCK_FRAMES*MAX_CHANNELS];
    struct stat st;
    if(!input||!output||(in=fopen(input,"rb"))==NULL)goto done;
    if(fstat(fileno(in),&st)||!S_ISREG(st.st_mode))goto done;
    status=WILLFLAC_UNSUPPORTED_WAV;
    if(st.st_size<44)goto done;
    size_t headbytes=st.st_size>MAX_WAV_PREFIX?MAX_WAV_PREFIX:(size_t)st.st_size;
    prefix=malloc(headbytes);
    if(!prefix){status=WILLFLAC_INPUT_IO;goto done;}
    if(fread(prefix,1,headbytes,in)!=headbytes){status=WILLFLAC_INPUT_IO;goto done;}
    wav_info w;
    if(!parse_wav_prefix(prefix,headbytes,(uint64_t)st.st_size,&w))goto done;
    uint32_t rate=w.rate;
    unsigned channels=w.channels;
    uint64_t frames=w.frames;
    if(!wav_header(canonical,rate,channels,frames))goto done;
    if(fseeko(in,(off_t)w.prefix_bytes,SEEK_SET)!=0){status=WILLFLAC_INPUT_IO;goto done;}
    status=WILLFLAC_OUTPUT_IO;
    out=new_output(output);
    if(!out)goto done;
    status=WILLFLAC_ENCODER_ERROR;
    enc=FLAC__stream_encoder_new();
    if(!enc||!FLAC__stream_encoder_set_channels(enc,channels)||
       !FLAC__stream_encoder_set_bits_per_sample(enc,16)||
       !FLAC__stream_encoder_set_sample_rate(enc,rate)||
       !FLAC__stream_encoder_set_compression_level(enc,5)||
       !FLAC__stream_encoder_set_verify(enc,true)||
       !FLAC__stream_encoder_set_total_samples_estimate(enc,frames))goto done;
    if(w.prefix_bytes!=44||memcmp(prefix,canonical,44)){
        wrapper=FLAC__metadata_object_new(FLAC__METADATA_TYPE_APPLICATION);
        if(!wrapper)goto done;
        memcpy(wrapper->data.application.id,WRAPPER_ID,4);
        if(!FLAC__metadata_object_application_set_data(wrapper,prefix,(uint32_t)w.prefix_bytes,true))goto done;
        blocks[0]=wrapper;
        if(!FLAC__stream_encoder_set_metadata(enc,blocks,1))goto done;
    }
    free(prefix);prefix=NULL;
    if(FLAC__stream_encoder_init_stream(enc,enc_write,enc_seek,enc_tell,NULL,out)!=
       FLAC__STREAM_ENCODER_INIT_STATUS_OK)goto done;
    initialized=1;
    uint64_t left=frames;
    while(left) {
        unsigned count=left>BLOCK_FRAMES?BLOCK_FRAMES:(unsigned)left;
        unsigned ns=count*channels;
        if(fread(raw,2,ns,in)!=ns){status=WILLFLAC_INPUT_IO;goto done;}
        for(unsigned i=0;i<ns;i++){
            unsigned v=le16(raw+2*i);
            pcm[i]=v<32768u?(FLAC__int32)v:(FLAC__int32)v-65536;
        }
        if(!FLAC__stream_encoder_process_interleaved(enc,pcm,count))goto done;
        left-=count;
    }
    if(fgetc(in)!=EOF||ferror(in)){status=WILLFLAC_INPUT_IO;goto done;}
    initialized=0;
    if(!FLAC__stream_encoder_finish(enc))goto done;
    status=WILLFLAC_OK;
done:
    if(enc){if(initialized)FLAC__stream_encoder_finish(enc);FLAC__stream_encoder_delete(enc);}
    if(wrapper)FLAC__metadata_object_delete(wrapper);
    free(prefix);
    if(in)fclose(in);
    if(out){if(!close_output(out)&&status==WILLFLAC_OK)status=WILLFLAC_OUTPUT_IO;
            if(status!=WILLFLAC_OK)unlink(output);}
    return status;
}

typedef struct {
    FILE *out;
    uint64_t total, written, expectedbytes;
    uint8_t *prefix;
    size_t prefix_bytes;
    uint32_t rate;
    unsigned channels;
    int header, error;
    uint8_t buf[BLOCK_FRAMES*MAX_CHANNELS*2];
} decode_state;
static void dec_metadata(const FLAC__StreamDecoder *d,const FLAC__StreamMetadata *m,void *v) {
    (void)d; decode_state *s=v;
    if(m->type!=FLAC__METADATA_TYPE_STREAMINFO)return;
    if(s->header){s->error=WILLFLAC_DECODER_ERROR;return;}
    const FLAC__StreamMetadata_StreamInfo *i=&m->data.stream_info;
    uint8_t h[44],md5[16]={0};
    if(i->bits_per_sample!=16||!memcmp(i->md5sum,md5,16)||
       !wav_header(h,i->sample_rate,i->channels,i->total_samples)){
        s->error=WILLFLAC_DECODER_ERROR;return;
    }
    const uint8_t *header=h;
    size_t header_bytes=44;
    uint64_t pcm_bytes=le32(h+40);
    if(s->prefix){
        wav_info w;
        if(!parse_wav_prefix(s->prefix,s->prefix_bytes,
                            (uint64_t)s->prefix_bytes+pcm_bytes,&w)||
           w.prefix_bytes!=s->prefix_bytes||w.frames!=i->total_samples||
           w.channels!=i->channels||w.rate!=i->sample_rate){
            s->error=WILLFLAC_DECODER_ERROR;return;
        }
        header=s->prefix;header_bytes=s->prefix_bytes;
    }
    if(s->expectedbytes&&header_bytes+pcm_bytes!=s->expectedbytes){
        s->error=WILLFLAC_DECODER_ERROR;return;
    }
    if(fwrite(header,1,header_bytes,s->out)!=header_bytes){
        s->error=WILLFLAC_OUTPUT_IO;return;
    }
    s->header=1;s->total=i->total_samples;s->rate=i->sample_rate;s->channels=i->channels;
}
static FLAC__StreamDecoderWriteStatus dec_write(const FLAC__StreamDecoder *d,
    const FLAC__Frame *f,const FLAC__int32 *const data[],void *v) {
    (void)d;decode_state *s=v;
    if(s->error||!s->header||f->header.channels!=s->channels||
       f->header.sample_rate!=s->rate||f->header.bits_per_sample!=16||
       f->header.blocksize>s->total-s->written)goto bad;
    for(unsigned start=0;start<f->header.blocksize;){
        unsigned count=f->header.blocksize-start;
        if(count>BLOCK_FRAMES)count=BLOCK_FRAMES;
        for(unsigned i=0;i<count;i++)
            for(unsigned c=0;c<s->channels;c++){
                int32_t sample=data[c][start+i];
                if(sample<INT16_MIN||sample>INT16_MAX)goto bad;
                put16(s->buf+2*(i*s->channels+c),(uint16_t)sample);
            }
        if(fwrite(s->buf,2*s->channels,count,s->out)!=count){
            s->error=WILLFLAC_OUTPUT_IO;goto bad;
        }
        start+=count;s->written+=count;
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
bad:
    if(!s->error)s->error=WILLFLAC_DECODER_ERROR;
    return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
}
static void dec_error(const FLAC__StreamDecoder *d,FLAC__StreamDecoderErrorStatus e,void *v) {
    (void)d;(void)e;decode_state *s=v;if(!s->error)s->error=WILLFLAC_DECODER_ERROR;
}
int willflac_decode_bounded(const char *input,const char *output,uint64_t expectedbytes) {
    if(!input||!output)return WILLFLAC_INPUT_IO;
    FILE *in=fopen(input,"rb");
    if(!in)return WILLFLAC_INPUT_IO;
    decode_state s={0};
    s.expectedbytes=expectedbytes;
    if(!read_wrapper(in,&s.prefix,&s.prefix_bytes)){
        free(s.prefix);fclose(in);return WILLFLAC_DECODER_ERROR;
    }
    s.out=new_output(output);
    if(!s.out){free(s.prefix);fclose(in);return WILLFLAC_OUTPUT_IO;}
    int ok=0, status=WILLFLAC_DECODER_ERROR;
    FLAC__StreamDecoder *dec=FLAC__stream_decoder_new();
    if(dec&&FLAC__stream_decoder_set_md5_checking(dec,true)){
        FLAC__StreamDecoderInitStatus init=FLAC__stream_decoder_init_FILE(
            dec,in,dec_write,dec_metadata,dec_error,&s);
        in=NULL; /* libFLAC now owns the input file, including on init failure. */
        if(init==FLAC__STREAM_DECODER_INIT_STATUS_OK){
            ok=FLAC__stream_decoder_process_until_end_of_stream(dec);
            int finished=FLAC__stream_decoder_finish(dec);
            if(ok&&finished&&!s.error&&s.header&&s.written==s.total)status=WILLFLAC_OK;
        }
    }
    if(dec)FLAC__stream_decoder_delete(dec);
    if(in)fclose(in);
    free(s.prefix);
    if(s.error)status=s.error;
    if(!close_output(s.out)&&status==WILLFLAC_OK)status=WILLFLAC_OUTPUT_IO;
    if(status!=WILLFLAC_OK)unlink(output);
    return status;
}

int willflac_decode(const char *input,const char *output) {
    return willflac_decode_bounded(input,output,0);
}
