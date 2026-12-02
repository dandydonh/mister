#include "gfx.h"
#include "storage.h"
/* ---- hardware ---- */
#define FB ((volatile uint8_t *)0x10040000U)
#define FBW ((volatile uint32_t *)0x10040000U)
#define PAL ((volatile uint32_t *)0x10050000U)
#define GFX_EN (*(volatile uint32_t *)0x20000044U)
#define FW 320
#define FH 200
static int active;
static uint8_t shared[16][3];static int shared_valid;   /* the screen's shared 16-colour picture palette */

/* ---- global palette: index 0 = transparent; entries 1..n are de-duplicated RGB values shared by all pictures ---- */
static uint32_t gpal[256];static unsigned gcount;
static unsigned pal_index(unsigned r,unsigned g,unsigned b){
  uint32_t rgb=(r<<16)|(g<<8)|b;
  for(unsigned i=1;i<=gcount;i++)if(gpal[i]==rgb)return i;
  if(gcount<255){gcount++;gpal[gcount]=rgb;PAL[gcount]=rgb;return gcount;}
  unsigned best=1;int bd=1<<30;   /* palette full: nearest existing colour */
  for(unsigned i=1;i<=gcount;i++){
    int dr=(int)r-(int)((gpal[i]>>16)&255),dg=(int)g-(int)((gpal[i]>>8)&255),db=(int)b-(int)(gpal[i]&255);
    int d=dr*dr+dg*dg+db*db;if(d<bd){bd=d;best=i;}
  }
  return best;
}

/* ---- unit <-> native pixel mapping: 1 unit = 1/4 native pixel, coordinates 1-based ---- */
static int fdiv4(int a){return a>=0?a/4:-((-a+3)/4);}
static int ux(int u){return fdiv4(u-1);}
/* ---- picture records (so pictures can follow scrolling text and be redrawn) ---- */
#define MAXREC 40
struct rec { uint16_t pic;int16_t y,x;uint8_t win,used;uint16_t w,h;int32_t off; };
/* decoded pictures (final framebuffer indices, 0 = transparent) are kept so scrolling blits them instead of inflating the PNG again */
/* the pool lives in free SDRAM (story copy is 512 KB at +0, container at +0x100000): 0x30080000..0x300fffff. SDRAM writes must be whole words. */
#define POOL_MAX 0x80000U
#define pool ((volatile uint8_t *)0x30080000U)
#define pool_w ((volatile uint32_t *)0x30080000U)
static uint32_t pool_top;
static struct rec recs[MAXREC];

/* ---- inflate (RFC 1951), canonical-Huffman decode by counts ---- */
struct huff { uint16_t count[16];uint16_t symbol[288]; };
static struct huff hlen,hdist;
static const volatile uint8_t *in_p;static uint32_t in_pos,in_end,in_chunk_end;static int in_err;
static uint32_t in_bitbuf;static unsigned in_bitcnt;
static uint8_t *out_buf;static uint32_t out_pos,out_max;
static uint32_t be32p(const volatile uint8_t *p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static unsigned in_byte(void){
  while(in_pos>=in_chunk_end){
    /* next chunk header after the CRC of the current one; only IDAT chunks continue the stream */
    uint32_t h=in_chunk_end+4;
    if(h+8>in_end){in_err=1;return 0;}
    if(be32p(in_p+h+4)!=0x49444154U){in_err=1;return 0;}
    in_pos=h+8;in_chunk_end=in_pos+be32p(in_p+h);
  }
  return in_p[in_pos++];
}
static unsigned getbits(unsigned need){
  uint32_t v=in_bitbuf;
  while(in_bitcnt<need){v|=(uint32_t)in_byte()<<in_bitcnt;in_bitcnt+=8;}
  in_bitbuf=v>>need;in_bitcnt-=need;
  return v&((1U<<need)-1);
}
static int hdecode(const struct huff *h){
  int code=0,first=0,index=0;
  for(unsigned len=1;len<=15;len++){
    code|=getbits(1);
    int count=h->count[len];
    if(code-count<first)return h->symbol[index+(code-first)];
    index+=count;first+=count;first<<=1;code<<=1;
  }
  return -1;
}
static int hconstruct(struct huff *h,const uint8_t *length,unsigned n){
  uint16_t offs[16];
  for(unsigned i=0;i<16;i++)h->count[i]=0;
  for(unsigned i=0;i<n;i++)h->count[length[i]]++;
  if(h->count[0]==n)return 0;
  int left=1;
  for(unsigned len=1;len<=15;len++){left<<=1;left-=h->count[len];if(left<0)return left;}
  offs[1]=0;for(unsigned len=1;len<15;len++)offs[len+1]=offs[len]+h->count[len];
  for(unsigned i=0;i<n;i++)if(length[i])h->symbol[offs[length[i]]++]=i;
  return left;
}
static const uint16_t lbase[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t lext[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t dbase[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t dext[30]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static int codes(void){
  for(;;){
    int sym=hdecode(&hlen);
    if(sym<0||in_err)return -1;
    if(sym<256){if(out_pos>=out_max)return -1;out_buf[out_pos++]=sym;}
    else if(sym==256)return 0;
    else{
      sym-=257;if(sym>=29)return -1;
      unsigned len=lbase[sym]+getbits(lext[sym]);
      int ds=hdecode(&hdist);if(ds<0||ds>=30)return -1;
      uint32_t dist=dbase[ds]+getbits(dext[ds]);
      if(dist>out_pos||out_pos+len>out_max)return -1;
      while(len--){out_buf[out_pos]=out_buf[out_pos-dist];out_pos++;}
    }
  }
}
static int inflate_stream(void){
  int last;
  do{
    last=getbits(1);unsigned type=getbits(2);
    if(type==0){
      in_bitbuf=0;in_bitcnt=0;
      unsigned len=in_byte();len|=in_byte()<<8;in_byte();in_byte();
      if(out_pos+len>out_max)return -1;
      while(len--)out_buf[out_pos++]=in_byte();
    }else if(type==1){
      uint8_t l[288];unsigned s=0;
      for(;s<144;s++)l[s]=8;for(;s<256;s++)l[s]=9;for(;s<280;s++)l[s]=7;for(;s<288;s++)l[s]=8;
      hconstruct(&hlen,l,288);
      for(s=0;s<30;s++)l[s]=5;
      hconstruct(&hdist,l,30);
      if(codes())return -1;
    }else if(type==2){
      static const uint8_t order[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
      uint8_t lengths[320];
      unsigned nlen=getbits(5)+257,ndist=getbits(5)+1,ncode=getbits(4)+4;
      if(nlen>286||ndist>30)return -1;
      unsigned i;
      for(i=0;i<19;i++)lengths[i]=0;
      for(i=0;i<ncode;i++)lengths[order[i]]=getbits(3);
      if(hconstruct(&hlen,lengths,19)!=0)return -1;
      i=0;
      while(i<nlen+ndist){
        int sym=hdecode(&hlen);if(sym<0||in_err)return -1;
        if(sym<16)lengths[i++]=sym;
        else{
          unsigned rep,val=0;
          if(sym==16){if(!i)return -1;val=lengths[i-1];rep=3+getbits(2);}
          else if(sym==17)rep=3+getbits(3);else rep=11+getbits(7);
          if(i+rep>nlen+ndist)return -1;
          while(rep--)lengths[i++]=val;
        }
      }
      if(hconstruct(&hlen,lengths,nlen)<0)return -1;
      if(hconstruct(&hdist,lengths+nlen,ndist)<0)return -1;
      if(codes())return -1;
    }else return -1;
  }while(!last);
  return 0;
}

/* ---- PNG decode into img[] (raw 4-bit rows, unfiltered), palette lookup into lut[] ---- */
#define IMG_MAX 32400U   /* 320x200 at 4 bits plus one filter byte per row = 32200 */
static uint8_t img[IMG_MAX];
static uint8_t lut[256];
static unsigned png_w,png_h,png_depth,png_stride;
static int png_decode(unsigned pic){
  const volatile uint8_t *d;uint32_t len;
  if(!storage_picture_png(pic,&d,&len)||len<33)return 0;
  if(be32p(d)!=0x89504e47U)return 0;
  uint8_t plte[768];unsigned nplte=0;uint8_t alpha[256];
  for(unsigned i=0;i<256;i++)alpha[i]=255;
  uint32_t pos=8,idat=0;int have_hdr=0;
  in_p=d;in_end=len;
  while(pos+12<=len){
    uint32_t cl=be32p(d+pos),ct=be32p(d+pos+4),cd=pos+8;
    if(cd+cl>len)return 0;
    if(ct==0x49484452U&&cl>=13){
      png_w=be32p(d+cd);png_h=be32p(d+cd+4);png_depth=d[cd+8];
      if(d[cd+9]!=3||d[cd+12]!=0||png_depth>8||!png_depth)return 0;   /* palette, non-interlaced only */
      have_hdr=1;
    }else if(ct==0x504c5445U){nplte=cl/3;if(nplte>256)nplte=256;for(unsigned i=0;i<nplte*3;i++)plte[i]=d[cd+i];}
    else if(ct==0x74524e53U){for(unsigned i=0;i<cl&&i<256;i++)alpha[i]=d[cd+i];}
    else if(ct==0x49444154U){idat=cd;in_pos=cd;in_chunk_end=cd+cl;break;}
    pos=cd+cl+4;
  }
  if(!have_hdr||!idat||!png_w||!png_h||png_w>FW||png_h>FH)return 0;
  png_stride=(png_w*png_depth+7)/8;
  uint32_t need=(uint32_t)(png_stride+1)*png_h;
  if(need>IMG_MAX)return 0;
  in_err=0;in_bitbuf=0;in_bitcnt=0;out_buf=img;out_pos=0;out_max=need;
  in_byte();in_byte();   /* zlib header */
  if(inflate_stream()||out_pos!=need)return 0;
  /* unfilter in place (bytes per pixel for filtering = 1 for depths <= 8) */
  for(unsigned y=0;y<png_h;y++){
    uint8_t *row=img+(uint32_t)y*(png_stride+1),*prev=y?row-(png_stride+1)+1:0;
    unsigned f=row[0];uint8_t *cur=row+1;
    for(unsigned x=0;x<png_stride;x++){
      int a=x?cur[x-1]:0,b=prev?prev[x]:0,c=(x&&prev)?prev[x-1]:0,v=cur[x];
      switch(f){
        case 1:v+=a;break;case 2:v+=b;break;case 3:v+=(a+b)>>1;break;
        case 4:{int p=a+b-c,pa=p>a?p-a:a-p,pb=p>b?p-b:b-p,pc=p>c?p-c:c-p;v+=(pa<=pb&&pa<=pc)?a:(pb<=pc?b:c);break;}
        default:break;
      }
      cur[x]=v;
    }
  }
  /* palette: transparent entries (alpha < 128) map to index 0 */
  /* Infocom's screen has ONE shared 16-colour palette: a normal picture loads its PLTE entries 2.. into it, an APal (adaptive) picture
   * keeps whatever is there (its own PLTE is just a placeholder: e.g. the compass arms and the status swatch use the banner's browns). */
  int adaptive=storage_picture_adaptive(pic);
  if(!adaptive||!shared_valid){
    for(unsigned i=0;i<nplte&&i<16;i++){shared[i][0]=plte[3*i];shared[i][1]=plte[3*i+1];shared[i][2]=plte[3*i+2];}
    if(!adaptive)shared_valid=1;
  }
  for(unsigned i=0;i<256;i++)lut[i]=0;
  for(unsigned i=0;i<nplte;i++){
    if(alpha[i]<128){lut[i]=0;continue;}
    if(adaptive&&i<16)lut[i]=pal_index(shared[i][0],shared[i][1],shared[i][2]);
    else lut[i]=pal_index(plte[3*i],plte[3*i+1],plte[3*i+2]);
  }
  return 1;
}
static unsigned png_pixel(unsigned x,unsigned y){
  const uint8_t *row=img+(uint32_t)y*(png_stride+1)+1;
  unsigned bit=x*png_depth,byte=row[bit>>3];
  return (byte>>(8-png_depth-(bit&7)))&((1U<<png_depth)-1);
}

/* ---- drawing ---- */
static void clear_native(int x0,int y0,int x1,int y1){   /* [x0,x1) x [y0,y1) */
  if(x0<0)x0=0;if(y0<0)y0=0;if(x1>FW)x1=FW;if(y1>FH)y1=FH;
  if(x0>=x1||y0>=y1)return;
  for(int y=y0;y<y1;y++){
    int x=x0;
    for(;x<x1&&(x&3);x++)FB[y*FW+x]=0;
    for(;x+4<=x1;x+=4)FBW[(y*FW+x)>>2]=0;
    for(;x<x1;x++)FB[y*FW+x]=0;
  }
}
/* blit w x h indices (0 = transparent) at native (px,py), clipped to [cx0,cx1) x [cy0,cy1) */
static void blit(const volatile uint8_t *src,unsigned w,unsigned h,int px,int py,int cx0,int cy0,int cx1,int cy1){
  if(cx0<0)cx0=0;if(cy0<0)cy0=0;if(cx1>FW)cx1=FW;if(cy1>FH)cy1=FH;
  for(unsigned y=0;y<h;y++){
    int fy=py+(int)y;if(fy<cy0||fy>=cy1)continue;
    const volatile uint8_t *row=src+(uint32_t)y*w;
    for(unsigned x=0;x<w;x++){
      int fx=px+(int)x;if(fx<cx0||fx>=cx1)continue;
      unsigned v=row[x];if(v)FB[fy*FW+fx]=v;
    }
  }
}
/* the decoded PNG (img/lut) straight to the plane, for pictures that did not fit the pool */
static void draw_img(int px,int py,int cx0,int cy0,int cx1,int cy1){
  if(cx0<0)cx0=0;if(cy0<0)cy0=0;if(cx1>FW)cx1=FW;if(cy1>FH)cy1=FH;
  for(unsigned y=0;y<png_h;y++){
    int fy=py+(int)y;if(fy<cy0||fy>=cy1)continue;
    for(unsigned x=0;x<png_w;x++){
      int fx=px+(int)x;if(fx<cx0||fx>=cx1)continue;
      unsigned v=lut[png_pixel(x,y)];if(v)FB[fy*FW+fx]=v;
    }
  }
}
/* draw a record, clipped: from the pool, else by decoding again */
static void draw_rec(const struct rec *r,int cx0,int cy0,int cx1,int cy1){
  if(r->off>=0){blit(pool+r->off,r->w,r->h,ux(r->x),ux(r->y),cx0,cy0,cx1,cy1);return;}
  if(png_decode(r->pic))draw_img(ux(r->x),ux(r->y),cx0,cy0,cx1,cy1);
}

void gfx_init(void){
  active=storage_pictures()&&1;
  GFX_EN=0;
  for(unsigned i=0;i<MAXREC;i++)recs[i].used=0;
  gcount=0;gpal[0]=0;shared_valid=0;pool_top=0;
  if(active){clear_native(0,0,FW,FH);GFX_EN=1;}
}
int gfx_active(void){return active;}
void gfx_clear_all(void){
  if(!active)return;
  for(unsigned i=0;i<MAXREC;i++)recs[i].used=0;
  pool_top=0;
  clear_native(0,0,FW,FH);
}
void gfx_draw(unsigned pic,int y,int x,unsigned win,int scrolls){
  (void)scrolls;
  if(!active)return;
  unsigned w,h;if(!storage_picture_size(pic,&w,&h))return;
  if(!png_decode(pic))return;
  int any=0;for(unsigned i=0;i<MAXREC;i++)if(recs[i].used){any=1;break;}
  if(!any)pool_top=0;
  unsigned slot=MAXREC;
  for(unsigned i=0;i<MAXREC;i++){if(recs[i].used&&recs[i].pic==pic&&recs[i].y==y&&recs[i].x==x){slot=i;break;}if(!recs[i].used&&slot==MAXREC)slot=i;}
  if(slot<MAXREC){
    struct rec *r=&recs[slot];r->used=1;r->pic=pic;r->y=y;r->x=x;r->win=win;r->w=png_w;r->h=png_h;r->off=-1;
    uint32_t n=(uint32_t)png_w*png_h;
    if(pool_top+n<=POOL_MAX){   /* always pooled now (512 KB): any picture may be redrawn when text scrolls */
      volatile uint32_t *dst=pool_w+(pool_top>>2);uint32_t acc=0;unsigned k=0;
      for(unsigned yy=0;yy<png_h;yy++)for(unsigned xx=0;xx<png_w;xx++){acc|=(uint32_t)lut[png_pixel(xx,yy)]<<(8*k);if(++k==4){*dst++=acc;acc=0;k=0;}}
      if(k)*dst=acc;
      r->off=pool_top;pool_top+=(n+3)&~3U;
    }
  }
  draw_img(ux(x),ux(y),0,0,FW,FH);
}
void gfx_erase_picture(unsigned pic,int y,int x){
  if(!active)return;
  unsigned w,h;if(!storage_picture_size(pic,&w,&h))return;
  for(unsigned i=0;i<MAXREC;i++)if(recs[i].used&&recs[i].pic==pic&&recs[i].y==y&&recs[i].x==x)recs[i].used=0;
  clear_native(ux(x),ux(y),ux(x)+(int)w,ux(y)+(int)h);
}
/* erase_window: clear the pixels under a unit rectangle and forget the pictures owned by that window */
void gfx_clear_units(unsigned y,unsigned x,unsigned height,unsigned width,int win){
  if(!active)return;
  if(win>=0)for(unsigned i=0;i<MAXREC;i++)if(recs[i].used&&recs[i].win==win)recs[i].used=0;
  clear_native(ux(x),ux(y),ux(x+width),ux(y+height));
}
/* scroll window text by 'lines' units (>0 up): the window's pictures move with it. Only the area they left and entered is cleared and
 * redrawn (from the pool), clipped to the window. */
void gfx_scroll(unsigned win,unsigned y,unsigned x,unsigned height,unsigned width,int lines){
  if(!active)return;
  int wx0=ux(x),wy0=ux(y),wx1=ux(x+width),wy1=ux(y+height);
  int bx0=FW,by0=FH,bx1=0,by1=0,any=0;
  for(unsigned i=0;i<MAXREC;i++)if(recs[i].used&&recs[i].win==win){
    struct rec *r=&recs[i];
    int ox=ux(r->x),oy=ux(r->y);
    r->y-=lines;
    int ny=ux(r->y);
    int ry0=oy<ny?oy:ny,ry1=(oy>ny?oy:ny)+(int)r->h;   /* union of the old and new rectangle */
    if(ox<bx0)bx0=ox;if(ox+(int)r->w>bx1)bx1=ox+(int)r->w;if(ry0<by0)by0=ry0;if(ry1>by1)by1=ry1;any=1;
    if(ny+(int)r->h<=wy0||ny>=wy1)r->used=0;   /* scrolled out above or below */
  }
  if(!any)return;
  if(bx0<wx0)bx0=wx0;if(by0<wy0)by0=wy0;if(bx1>wx1)bx1=wx1;if(by1>wy1)by1=wy1;
  if(bx0>=bx1||by0>=by1)return;
  /* Flicker-free path: every row of the area is composed in a line buffer (all pooled pictures over a transparent background) and
   * written once, so the plane never shows the cleared area between the clear and the redraw. Unpooled pictures use the old path. */
  int pooled=1;
  for(unsigned i=0;i<MAXREC;i++)if(recs[i].used&&recs[i].off<0){
    const struct rec *r=&recs[i];int rx=ux(r->x),ry=ux(r->y);
    if(!(rx>=bx1||rx+(int)r->w<=bx0||ry>=by1||ry+(int)r->h<=by0)){pooled=0;break;}
  }
  if(!pooled){
    clear_native(bx0,by0,bx1,by1);
    for(unsigned i=0;i<MAXREC;i++)if(recs[i].used){
      const struct rec *r=&recs[i];int rx=ux(r->x),ry=ux(r->y);
      if(rx>=bx1||rx+(int)r->w<=bx0||ry>=by1||ry+(int)r->h<=by0)continue;   /* does not touch the redrawn area: no decode */
      draw_rec(r,bx0,by0,bx1,by1);
    }
    return;
  }
  static uint8_t line[FW+4];
  for(int y=by0;y<by1;y++){
    for(int x=bx0;x<bx1;x++)line[x]=0;
    for(unsigned i=0;i<MAXREC;i++)if(recs[i].used){
      const struct rec *r=&recs[i];int rx=ux(r->x),ry=ux(r->y);
      if(y<ry||y>=ry+(int)r->h||rx>=bx1||rx+(int)r->w<=bx0)continue;
      const volatile uint8_t *src=pool+r->off+(uint32_t)(y-ry)*r->w;
      int x0=rx>bx0?rx:bx0,x1=rx+(int)r->w<bx1?rx+(int)r->w:bx1;
      for(int x=x0;x<x1;x++){unsigned v=src[x-rx];if(v)line[x]=v;}
    }
    int x=bx0;
    for(;x<bx1&&(x&3);x++)FB[y*FW+x]=line[x];
    for(;x+4<=bx1;x+=4)FBW[(y*FW+x)>>2]=line[x]|((uint32_t)line[x+1]<<8)|((uint32_t)line[x+2]<<16)|((uint32_t)line[x+3]<<24);
    for(;x<bx1;x++)FB[y*FW+x]=line[x];
  }
}
