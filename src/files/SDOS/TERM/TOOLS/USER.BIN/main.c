#include "user_api.h"
static int equal(const char* a,const char* b){while(*a&&*b){char c=*a++;if(c>='a'&&c<='z')c-=32;if(c!=*b++)return 0;}return *a==*b;}
static int arg(const char** p,char* out,usize cap){
    while(**p==' '||**p=='\t')(*p)++;char quote=0;if(**p=='"'||**p=='\'')quote=*(*p)++;
    usize n=0;while(**p&&(quote?**p!=quote:**p!=' '&&**p!='\t')){if(n+1>=cap)return -1;out[n++]=*(*p)++;}out[n]=0;
    if(quote){if(**p!=quote)return -1;(*p)++;}return 0;
}
static void number(const struct KernelApi* a,u32 n){char b[12];int i=11;b[i]=0;do{b[--i]=(char)('0'+n%10);n/=10;}while(n);a->print(b+i);}
static void show(const struct KernelApi* a,const struct UserInfo* u){a->print(u->name);a->print(" UID=");number(a,u->uid);a->print(" groups=");a->print(u->groups);a->print(" home=");a->print(u->home);a->print(u->locked?" [password locked]\n":"\n");}
void app_main(const struct KernelApi* a){
    if(!a->user_control){a->print("USER API unavailable.\n");return;}
    const char* p=a->get_command_line();char command[32],action[32],extra[2];struct UserRequest r={0};struct UserInfo u;u32 op=0;
    struct UserHomeRequest home={.size=sizeof(home)};
    if(arg(&p,command,sizeof(command)))goto help;
    if(!*command||equal(command,"INFO")){if(!a->user_control(USER_CURRENT,0,&u,sizeof(u))){show(a,&u);a->print("Home: ");a->print(u.home);a->print("\n");}return;}
    if(equal(command,"LIST")){for(r.index=0;!a->user_control(USER_LIST,&r,&u,sizeof(u));r.index++)show(a,&u);return;}
    if(equal(command,"APPS")){
        struct UserAppRequest q={.size=sizeof(q)};u32 index=0;
        for(;q.index=index,!a->user_control(USER_APP_LIST,(const struct UserRequest*)&q,(struct UserInfo*)&q,sizeof(q));index++){
            a->print(q.name);a->print(" AUID=");number(a,q.auid);a->print(" owner=");number(a,q.owner);a->print(" home=");a->print(q.home);a->print("\n");
            for(int i=0;i<USER_APP_GRANTS;i++)if(*q.grants[i].path){a->print(q.grants[i].write?"  read+write ":"  read       ");a->print(q.grants[i].path);a->print("\n");}
        }
        if(!index)a->print("No app users now.\n");
        return;
    }
    if(equal(command,"HOME")){
        if(arg(&p,home.user.name,sizeof(home.user.name))||!*home.user.name||arg(&p,home.home,sizeof(home.home))||!*home.home)goto help;
        op=USER_SET_HOME;
    }else if(equal(command,"GROUP")){
        if(arg(&p,action,sizeof(action)))goto help;
        if(equal(action,"LIST")){for(r.index=0;r.index<16;r.index++)if(!a->user_control(USER_GROUP_LIST,&r,&u,sizeof(u))){a->print(u.name);a->print(" GUID=");number(a,u.uid);a->print("\n");}return;}
        op=equal(action,"ADD")?USER_GROUP_ADD:equal(action,"REMOVE")?USER_GROUP_REMOVE:0;
        if(!op||arg(&p,r.group,sizeof(r.group))||!*r.group||arg(&p,r.name,sizeof(r.name)))goto help;
        if(*r.name>='0'&&*r.name<='9'){          /* an app user, by its number */
            struct UserAppRequest q={.size=sizeof(q)};const char* s=r.name;
            while(*s>='0'&&*s<='9')q.auid=q.auid*10+(u32)(*s++-'0');
            if(q.auid>=USER_APP_LAST&&!*s){
                for(int i=0;i<32;i++)q.group[i]=r.group[i];
                int rc=a->user_control(op==USER_GROUP_ADD?USER_APP_GROUP_ADD:USER_APP_GROUP_REMOVE,(const struct UserRequest*)&q,(struct UserInfo*)&q,sizeof(q));
                a->print(!rc?"OK\n":rc==USER_DENIED?"Permission denied\n":rc==USER_NOT_FOUND?"Not found\n":"Operation failed\n");return;
            }
        }
    }else {
        op=equal(command,"LOGIN")?USER_LOGIN:equal(command,"RESETPASSWD")?USER_RESETPASSWD:equal(command,"CREATE")?USER_CREATE:equal(command,"DELETE")?USER_DELETE:0;
        if(!op||arg(&p,r.name,sizeof(r.name))||!*r.name)goto help;
        if((op==USER_LOGIN||op==USER_RESETPASSWD)&&arg(&p,r.password,sizeof(r.password)))goto help;
    }
    if(arg(&p,extra,sizeof(extra))||*extra)goto help;
    a->print(op==USER_RESETPASSWD?"Updating password hash...\n":"");
    int rc=a->user_control(op,op==USER_SET_HOME?&home.user:&r,0,0);volatile char* wipe=r.password;for(usize i=0;i<sizeof(r.password);i++)wipe[i]=0;
    static const char* errors[]={"OK","Permission denied or incorrect password","Invalid arguments","Not found","Already exists (or retained home directory exists)","Database I/O failed","Account/API busy","Capacity exhausted"};
    a->print(rc<=0&&rc>=-7?errors[-rc]:"Operation failed");a->print("\n");
    if(!rc&&op==USER_LOGIN)a->print("Switched this terminal; existing sibling apps keep their user.\n");
    if(!rc&&op==USER_CREATE)a->print("Account starts locked. Use USER RESETPASSWD to enable password login.\n");
    if(!rc&&op==USER_DELETE)a->print("Home files retained; no user data deleted.\n");
    if(!rc&&op==USER_SET_HOME)a->print("Home changed. Existing files are not moved.\n");
    return;
help:a->print("USER INFO | LIST | LOGIN username [password]\nUSER CREATE username | DELETE username\nUSER RESETPASSWD username new_password\nUSER HOME username /new/home/path (admin; does not move files)\nUSER GROUP LIST | ADD group [username] | REMOVE group [username]\nUSER APPS (app users that exist now); USER GROUP also takes their AUID instead of a username\ncanlogin controls login-screen eligibility. Quote passwords containing spaces.\nNew accounts have no password login until set.\n");
}
