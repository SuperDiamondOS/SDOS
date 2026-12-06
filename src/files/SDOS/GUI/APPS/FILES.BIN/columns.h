#ifndef SDOS_FILES_COLUMNS_H
#define SDOS_FILES_COLUMNS_H

#define FILES_COLUMN_COUNT 6
#define FILES_COLUMN_NAME 0
#define FILES_COLUMN_SIZE 1
#define FILES_COLUMN_TYPE 2
#define FILES_COLUMN_CREATED 3
#define FILES_COLUMN_MODIFIED 4
#define FILES_COLUMN_ATTRIBUTES 5
#define FILES_COLUMN_MIN 48
#define FILES_COLUMN_MAX 640
#define FILES_COLUMNS_PATH "~/.AppData/SDOS/settings/files-columns.ini"
struct FilesColumns {u8 order[FILES_COLUMN_COUNT],visible;u16 width[FILES_COLUMN_COUNT];};
static const char* const files_column_names[FILES_COLUMN_COUNT]={"Name","Size","Type","Created","Modified","Attributes"};
static void files_columns_default(struct FilesColumns* c) {
    *c=(struct FilesColumns){.order={0,1,2,3,4,5},.visible=23,.width={208,88,88,160,160,104}};
}
static int files_columns_valid(const struct FilesColumns* c) {
    unsigned seen=0;
    if(!c->visible||(c->visible&~63U))return 0;
    for(int i=0;i<FILES_COLUMN_COUNT;i++) {
        if(c->order[i]>=FILES_COLUMN_COUNT||(seen&(1U<<c->order[i]))||
           c->width[i]<FILES_COLUMN_MIN||c->width[i]>FILES_COLUMN_MAX)return 0;
        seen|=1U<<c->order[i];
    }
    return seen==63U;
}
static int files_columns_toggle(struct FilesColumns* c,int id) {
    if(id<0||id>=FILES_COLUMN_COUNT)return -1;
    unsigned mask=c->visible^(1U<<id);if(!mask)return -1;
    c->visible=(u8)mask;return 0;
}
static int files_columns_move(struct FilesColumns* c,int index,int delta) {
    int next=index+delta;
    if(index<0||index>=FILES_COLUMN_COUNT||next<0||next>=FILES_COLUMN_COUNT)return index;
    u8 id=c->order[index];c->order[index]=c->order[next];c->order[next]=id;return next;
}
static int files_columns_total(const struct FilesColumns* c) {
    int width=0;for(int id=0;id<FILES_COLUMN_COUNT;id++)if(c->visible&(1U<<id))width+=c->width[id];return width;
}
static int files_columns_number(const char** p,unsigned* value) {
    unsigned n=0;int digits=0;
    while(**p>='0'&&**p<='9') {
        if(n>100000U)return -1;
        n=n*10U+(unsigned)(*(*p)++-'0');digits++;
    }
    if(!digits)return -1;*value=n;return 0;
}
static int files_columns_parse(struct FilesColumns* c,const char* data,usize length) {
    struct FilesColumns candidate;files_columns_default(&candidate);
    unsigned fields=0;usize pos=0;
    while(pos<length) {
        char line[128];usize n=0;
        while(pos<length&&data[pos]!='\n') {
            char ch=data[pos++];if(!ch||n+1>=sizeof(line))return -1;
            if(ch!='\r')line[n++]=ch;
        }
        if(pos<length)pos++;line[n]=0;
        if(!n||line[0]=='#'||line[0]==';')continue;
        unsigned bit=0;int count=1;const char* p=line;
        const char* keys[]={"version=","order=","visible=","widths="};
        for(int k=0;k<4;k++) {
            usize i=0;while(keys[k][i]&&line[i]==keys[k][i])i++;
            if(!keys[k][i]){bit=1U<<k;p=line+i;break;}
        }
        if(!bit)continue;
        if(fields&bit)return -1;fields|=bit;
        if(bit==2||bit==8)count=FILES_COLUMN_COUNT;
        for(int i=0;i<count;i++) {
            unsigned v;if(files_columns_number(&p,&v))return -1;
            if(bit==1&&v!=1)return -1;
            if(bit==2){if(v>=FILES_COLUMN_COUNT)return -1;candidate.order[i]=(u8)v;}
            if(bit==4){if(v>63)return -1;candidate.visible=(u8)v;}
            if(bit==8){if(v<FILES_COLUMN_MIN||v>FILES_COLUMN_MAX)return -1;candidate.width[i]=(u16)v;}
            if(i+1<count){if(*p++!=',')return -1;}
        }
        while(*p==' '||*p=='\t')p++;
        if(*p)return -1;
    }
    if(fields!=15||!files_columns_valid(&candidate))return -1;
    *c=candidate;return 0;
}
static usize files_columns_encode(const struct FilesColumns* c,char out[256]) {
    static const char* const prefixes[]={"version=1\norder=","\nvisible=","\nwidths="};
    usize n=0;
    for(int field=0;field<3;field++) {
        const char* text=prefixes[field];while(*text)out[n++]=*text++;
        int count=field==1?1:FILES_COLUMN_COUNT;
        for(int i=0;i<count;i++) {
            unsigned v=field==0?c->order[i]:field==1?c->visible:c->width[i];
            char digits[12];int d=0;do {digits[d++]=(char)('0'+v%10U);v/=10U;}while(v);
            if(i)out[n++]=',';while(d)out[n++]=digits[--d];
        }
    }
    out[n++]='\n';out[n]=0;return n;
}
static int files_columns_load(const struct KernelApi* api,struct FilesColumns* c) {
    files_columns_default(c);
    if(!api->fs_read_file)return 0;
    char data[768];usize length=0;
    if(api->fs_read_file(FILES_COLUMNS_PATH,data,sizeof(data),&length))return 0;
    if(length>=sizeof(data))return -1;
    return files_columns_parse(c,data,length);
}
static int files_columns_save(const struct KernelApi* api,const struct FilesColumns* c) {
    if(!files_columns_valid(c)||!api->fs_write_file||!api->fs_is_dir||!api->fs_mkdir)return -1;
    const char* dirs[]={"~/.AppData","~/.AppData/SDOS","~/.AppData/SDOS/settings"};
    for(unsigned i=0;i<3;i++)if(!api->fs_is_dir(dirs[i])&&api->fs_mkdir(dirs[i]))return -1;
    char data[256];usize length=files_columns_encode(c,data);
    return api->fs_write_file(FILES_COLUMNS_PATH,data,length);
}

/* No 64-bit division helpers: shared i686/ARM freestanding builds need only
   shifts and bounded 32-bit arithmetic for sizes, ratios and ETA. */
static unsigned files_ratio(unsigned long long part,unsigned long long total,unsigned scale) {
    if(!total||!scale)return 0;if(part>=total)return scale;
    while(total>0xFFFFFFFFU/scale){total>>=1;part>>=1;}
    return (unsigned)part*scale/(unsigned)total;
}
static void files_format_size(unsigned long long bytes,char out[32]) {
    const char* units[]={" B"," KiB"," MiB"," GiB"," TiB"," PiB"};
    int unit=0;unsigned fraction=0;
    while(bytes>=1024U&&unit<5){fraction=(unsigned)(bytes&1023U)*10U/1024U;bytes>>=10;unit++;}
    unsigned number=bytes>0xFFFFFFFFULL?0xFFFFFFFFU:(unsigned)bytes;
    char digits[12];int n=0;do{digits[n++]=(char)('0'+number%10U);number/=10U;}while(number);
    int p=0;while(n)out[p++]=digits[--n];
    if(unit){out[p++]='.';out[p++]=(char)('0'+fraction);}
    const char* suffix=units[unit];while(*suffix)out[p++]=*suffix++;out[p]=0;
}
static void files_format_time(const struct FsTimestamp* t,char out[32]) {
    const unsigned values[]={t->year,t->month,t->day,t->hour,t->minute,t->second};
    const int widths[]={4,2,2,2,2,2};const char separators[]={'-','-',' ',':',':',0};
    if(t->year<1980||t->year>9999||!t->month||t->month>12||!t->day||t->day>31||t->hour>23||t->minute>59||t->second>59) {
        out[0]='-';out[1]='-';out[2]=0;return;
    }
    int p=0;
    for(int field=0;field<6;field++) {
        unsigned v=values[field];int w=widths[field];
        for(int i=w-1;i>=0;i--){out[p+i]=(char)('0'+v%10U);v/=10U;}p+=w;
        if(separators[field])out[p++]=separators[field];
    }
    out[p]=0;
}
static const char* files_column_text(int id,const struct FilesRow* row,char out[64]) {
    if(id==FILES_COLUMN_NAME)return row->entry.name;
    if(id==FILES_COLUMN_SIZE){if(row->entry.is_directory)return "--";files_format_size(row->entry.size,out);return out;}
    if(id==FILES_COLUMN_TYPE){
        if(row->entry.is_directory)return "Folder";
        const char* dot=0;for(const char* p=row->entry.name;*p;p++)if(*p=='.')dot=p+1;
        if(!dot||!*dot)return "File";
        int n=0;while(dot[n]&&n<12){char ch=dot[n];out[n]=ch>='a'&&ch<='z'?(char)(ch-32):ch;n++;}
        out[n++]=' ';out[n++]='f';out[n++]='i';out[n++]='l';out[n++]='e';out[n]=0;return out;
    }
    if(!row->metadata_state)return "...";
    if(row->metadata_state==2)return "Unavailable";
    if(id==FILES_COLUMN_CREATED||id==FILES_COLUMN_MODIFIED){
        u32 flag=id==FILES_COLUMN_CREATED?FS_META_CREATED:FS_META_MODIFIED;
        if(!(row->metadata.valid&flag))return "--";
        files_format_time(id==FILES_COLUMN_CREATED?&row->metadata.created:&row->metadata.modified,out);return out;
    }
    if(!(row->metadata.valid&FS_META_ATTRIBUTES))return "--";
    int n=0;const char labels[]={'R','H','S','D','A'};const u32 flags[]={1,2,4,16,32};
    for(int i=0;i<5;i++)if(row->metadata.attributes&flags[i]){if(n)out[n++]=' ';out[n++]=labels[i];}
    out[n]=0;return n?out:"--";
}
#endif
