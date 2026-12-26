#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "willflac.h"
#include <FLAC/stream_encoder.h>
#include <FLAC/stream_decoder.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK_FRAMES 4096u
#define MAX_CHANNELS 2u
#define MAX_DATA_BYTES (UINT32_MAX-36u)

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
    uint8_t h[44],canonical[44],raw[BLOCK_FRAMES*MAX_CHANNELS*2];
    FLAC__int32 pcm[BLOCK_FRAMES*MAX_CHANNELS];
    struct stat st;
    if(!input||!output||(in=fopen(input,"rb"))==NULL)goto done;
    if(fstat(fileno(in),&st)||!S_ISREG(st.st_mode))goto done;
    status=WILLFLAC_UNSUPPORTED_WAV;
    if(fread(h,1,sizeof h,in)!=sizeof h)goto done;
    uint32_t rate=le32(h+24),bytes=le32(h+40);
    unsigned channels=le16(h+22);
    if(channels<1||channels>MAX_CHANNELS||bytes%(2*channels))goto done;
    uint64_t frames=bytes/(2*channels);
    if(!wav_header(canonical,rate,channels,frames)||memcmp(h,canonical,44)||
       st.st_size!=(off_t)(44ull+bytes))goto done;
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
    if(in)fclose(in);
    if(out){if(!close_output(out)&&status==WILLFLAC_OK)status=WILLFLAC_OUTPUT_IO;
            if(status!=WILLFLAC_OK)unlink(output);}
    return status;
}

typedef struct {
    FILE *out;
    uint64_t total, written, expectedbytes;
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
    if (s->expectedbytes && ((uint64_t)le32(h+40)+44u)!=s->expectedbytes) {
        s->error=WILLFLAC_DECODER_ERROR;return;
    }
    if(fwrite(h,1,44,s->out)!=44){s->error=WILLFLAC_OUTPUT_IO;return;}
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
    FILE *test=fopen(input,"rb");
    if(!test)return WILLFLAC_INPUT_IO;
    fclose(test);
    decode_state s={0};
    s.expectedbytes=expectedbytes;
    s.out=new_output(output);
    if(!s.out)return WILLFLAC_OUTPUT_IO;
    int ok=0, status=WILLFLAC_DECODER_ERROR;
    FLAC__StreamDecoder *dec=FLAC__stream_decoder_new();
    if(dec&&FLAC__stream_decoder_set_md5_checking(dec,true)&&
       FLAC__stream_decoder_init_file(dec,input,dec_write,dec_metadata,dec_error,&s)==
       FLAC__STREAM_DECODER_INIT_STATUS_OK){
        ok=FLAC__stream_decoder_process_until_end_of_stream(dec);
        int finished=FLAC__stream_decoder_finish(dec);
        if(ok&&finished&&!s.error&&s.header&&s.written==s.total)status=WILLFLAC_OK;
    }
    if(dec)FLAC__stream_decoder_delete(dec);
    if(s.error)status=s.error;
    if(!close_output(s.out)&&status==WILLFLAC_OK)status=WILLFLAC_OUTPUT_IO;
    if(status!=WILLFLAC_OK)unlink(output);
    return status;
}

int willflac_decode(const char *input,const char *output) {
    return willflac_decode_bounded(input,output,0);
}
