#include "jpeg_preview.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <jpeglib.h>

#define JPEG_FILE_LIMIT (12U*1024U*1024U)
#define JPEG_PIXELS_LIMIT 40000000ULL
#define JPEG_COEFFICIENT_LIMIT (12ULL*1024ULL*1024ULL)

typedef struct {
    struct jpeg_decompress_struct decoder;
    struct jpeg_error_mgr errors;
    struct jpeg_progress_mgr progress;
    jmp_buf jump;
    void (*yield)(void *);
    void *opaque;
    char message[JMSG_LENGTH_MAX];
} preview_t;
static void failure(j_common_ptr c){preview_t *p=c->client_data;(*c->err->format_message)(c,p->message);longjmp(p->jump,1);}
static void quiet(j_common_ptr c){(void)c;}
static void monitor(j_common_ptr c){preview_t *p=c->client_data;if(p->yield)p->yield(p->opaque);}
static uint64_t coefficient_bytes(const struct jpeg_decompress_struct *c)
{
    // Progressive/multiscan decoding needs quantized coefficients at native
    // resolution, even when the displayed picture is scaled down.
    uint64_t mcu_w=(uint64_t)c->max_h_samp_factor*8U,mcu_h=(uint64_t)c->max_v_samp_factor*8U;
    if(!mcu_w||!mcu_h)return UINT64_MAX;
    uint64_t blocks=0;
    for(int i=0;i<c->num_components;i++)blocks+=(unsigned)c->comp_info[i].h_samp_factor*(unsigned)c->comp_info[i].v_samp_factor;
    return ((c->image_width+mcu_w-1)/mcu_w)*((c->image_height+mcu_h-1)/mcu_h)*blocks*sizeof(JBLOCK);
}
bool jpeg_preview_decode(const uint8_t *jpeg,size_t size,uint16_t *pixels,unsigned width,unsigned height,
                         void (*progress)(void *),void *opaque,char *error,size_t cap)
{
    if(!jpeg||size<4||size>JPEG_FILE_LIMIT||!pixels||!width||!height||width>2048||height>2048){snprintf(error,cap,"Invalid JPEG or preview size (12 MB file limit).");return false;}
    preview_t *p=calloc(1,sizeof *p);if(!p){snprintf(error,cap,"Not enough memory for JPEG decoder.");return false;}
    p->yield=progress;p->opaque=opaque;
    struct jpeg_decompress_struct *c=&p->decoder;
    c->err=jpeg_std_error(&p->errors);p->errors.error_exit=failure;p->errors.output_message=quiet;c->client_data=p;
    if(setjmp(p->jump)){
        snprintf(error,cap,"JPEG: %.150s",p->message[0]?p->message:"decode failed");jpeg_destroy_decompress(c);free(p);return false;
    }
    jpeg_create_decompress(c);c->client_data=p;
    p->progress.progress_monitor=monitor;c->progress=&p->progress;
    c->mem->max_memory_to_use=(long)JPEG_COEFFICIENT_LIMIT;
    jpeg_mem_src(c,jpeg,(unsigned long)size);
    if(jpeg_read_header(c,TRUE)!=JPEG_HEADER_OK){snprintf(error,cap,"JPEG header is invalid.");goto fail;}
    if(!c->image_width||!c->image_height||(uint64_t)c->image_width*c->image_height>JPEG_PIXELS_LIMIT){snprintf(error,cap,"JPEG is too large (40 megapixel limit).");goto fail;}
    if(jpeg_has_multiple_scans(c)&&coefficient_bytes(c)>JPEG_COEFFICIENT_LIMIT){snprintf(error,cap,"Progressive JPEG needs too much memory. Resize it or save as baseline JPEG.");goto fail;}
    // Decode at the smallest scale that still covers the target. Large files
    // never require a full RGB framebuffer in PSRAM.
    unsigned dw=width,dh=height;
    if((uint64_t)c->image_width*height>(uint64_t)c->image_height*width)dh=(unsigned)((uint64_t)c->image_height*width/c->image_width);
    else dw=(unsigned)((uint64_t)c->image_width*height/c->image_height);
    if(!dw)dw=1;
    if(!dh)dh=1;
    c->scale_num=1;c->scale_denom=1;
    for(unsigned d=8;d>=2;d/=2){if((c->image_width+d-1)/d>=dw&&(c->image_height+d-1)/d>=dh){c->scale_denom=d;break;}}
    const bool cmyk=c->jpeg_color_space==JCS_CMYK||c->jpeg_color_space==JCS_YCCK;
    c->out_color_space=cmyk?JCS_CMYK:JCS_RGB;c->dct_method=JDCT_IFAST;c->do_fancy_upsampling=FALSE;
    if(!jpeg_start_decompress(c)||!c->output_width||!c->output_height||c->output_components!=(cmyk?4:3)){snprintf(error,cap,"JPEG color format is unsupported.");goto fail;}
    if(c->output_width>65535U){snprintf(error,cap,"JPEG row is too wide.");goto fail;}
    JSAMPARRAY row=(*c->mem->alloc_sarray)((j_common_ptr)c,JPOOL_IMAGE,c->output_width*(unsigned)c->output_components,1);
    memset(pixels,0,(size_t)width*height*sizeof *pixels);
    unsigned out_y=0,x0=(width-dw)/2,y0=(height-dh)/2;
    while(c->output_scanline<c->output_height){
        JDIMENSION sy=c->output_scanline;if(jpeg_read_scanlines(c,row,1)!=1){snprintf(error,cap,"JPEG scanline could not be decoded.");goto fail;}
        while(out_y<dh&&(uint64_t)out_y*c->output_height/dh==sy){
            uint16_t *dst=pixels+(size_t)(y0+out_y)*width+x0;
            for(unsigned x=0;x<dw;x++){
                size_t sx=(size_t)((uint64_t)x*c->output_width/dw)*(unsigned)c->output_components;
                unsigned r=row[0][sx],g=row[0][sx+1],b=row[0][sx+2];
                if(cmyk){unsigned k=row[0][sx+3];if(c->saw_Adobe_marker){r=r*k/255;g=g*k/255;b=b*k/255;}else{r=(255-r)*(255-k)/255;g=(255-g)*(255-k)/255;b=(255-b)*(255-k)/255;}}
                dst[x]=(uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
            }
            ++out_y;
        }
        if(p->yield)p->yield(p->opaque);
    }
    if(out_y!=dh||!jpeg_finish_decompress(c)||p->errors.num_warnings){snprintf(error,cap,"JPEG is incomplete or damaged.");goto fail;}
    jpeg_destroy_decompress(c);free(p);if(cap)error[0]=0;return true;
fail:
    jpeg_destroy_decompress(c);free(p);return false;
}
