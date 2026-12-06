#include "routerspot.h"

void rs_wifi_script(struct RsClient* c){
    static const char script[]=
        "'use strict';document.querySelectorAll('form').forEach(form=>{"
        "const mode=form.querySelector('select[name=mode]');if(!mode)return;"
        "const owe=form.querySelector('#owe-transition');const update=()=>{if(owe)owe.hidden=mode.value!=='OWE';};"
        "mode.addEventListener('change',()=>{const old=form.querySelector('input[name=ack_open]');if(old)old.remove();update();});update();"
        "form.addEventListener('submit',event=>{"
        "if(event.submitter&&event.submitter.name==='step'&&event.submitter.value==='back')return;"
        "if(mode.value!=='OPEN'||mode.dataset.current==='OPEN')return;"
        "if(event.submitter&&event.submitter.name==='ack_open')return;"
        "const old=form.querySelector('input[name=ack_open]');if(old)old.remove();"
        "if(typeof window.confirm!=='function')return;"
        "if(!window.confirm('Warning. Open Wi-Fi networks are not encrypted. Nearby devices can read unencrypted HTTP traffic. Use WPA2-Personal to encrypt the wireless link; OWE / Enhanced Open is not implemented by this driver yet. Continue with Open?')){event.preventDefault();return;}"
        "const ack=document.createElement('input');ack.type='hidden';ack.name='ack_open';ack.value='yes';form.appendChild(ack);"
        "});});";
    rs_reply(c,200,"application/javascript; charset=utf-8",script,0);
}
