#include "file_associations.h"
void app_main(const struct KernelApi* a){
    char path[512];if(assoc_copy(path,a->get_command_line(),sizeof(path)))return;usize n=assoc_len(path);
    if(n>=2&&path[0]=='"'&&path[n-1]=='"'){for(usize i=1;i<n-1;i++)path[i-1]=path[i];path[n-2]=0;}
    int rc=assoc_launch(a,path,0);if(rc)a->print(rc==-2?"No text-mode association. Use TEXTEDIT or configure ~/.AppData/SDOS/settings/ASSOC.INI.\n":"Could not start associated application.\n");
}
