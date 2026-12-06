/* Installed inside WEB.JS's closure, never exposing the native binding to a page. */
globalThis.__installFrames=(native,nodes,call,dispatchTrusted,objectURLInfo)=>{
  'use strict';
  const window=globalThis,document=globalThis.document;
  let selfId=0,parentId=0;
  const proxies=new Map();
  const hasProxy=Function.prototype.call.bind(Map.prototype.has,proxies);
  const getProxy=Function.prototype.call.bind(Map.prototype.get,proxies);
  const setProxy=Function.prototype.call.bind(Map.prototype.set,proxies);
  const getNode=Function.prototype.call.bind(Map.prototype.get,nodes);
  const FrameProxy=Proxy,FrameEvent=Event,createObject=Object.create,hasOwn=Object.hasOwn,toString=String;
  const defineProperties=Object.defineProperties,defineProperty=Object.defineProperty;
  const readonly=value=>({value,enumerable:true,configurable:false,writable:false});
  let deliveryEpoch,deliveryDepth=0;
  function deliver(target,kind,type,build){
    if(deliveryEpoch!==native.epoch){deliveryEpoch=native.epoch;deliveryDepth=0;}
    const outer=deliveryDepth++===0;
    try{
      const event=build();
      defineProperty(event,'type',{value:type,enumerable:true,configurable:false,writable:false});
      return dispatchTrusted(target,event,outer?kind:'');
    }finally{deliveryDepth--;}
  }
  const enqueue=Promise.prototype.then.bind(Promise.resolve());
  const denied=()=>{const e=new Error('Blocked access to an isolated frame');e.name='SecurityError';throw e;};
  const remote=id=>native.frameWindow(id)||denied();
  // Capture reflection before page code can replace it. The native membrane
  // wraps every result/argument, including accessors, constructors and events.
  const reflect={get:Reflect.get,set:Reflect.set,has:Reflect.has,ownKeys:Reflect.ownKeys,
    getOwnPropertyDescriptor:Reflect.getOwnPropertyDescriptor,defineProperty:Reflect.defineProperty,
    deleteProperty:Reflect.deleteProperty,getPrototypeOf:Reflect.getPrototypeOf,setPrototypeOf:Reflect.setPrototypeOf};
  function send(id,value,origin='/',transfer=[]){
    if(origin&&typeof origin==='object'){transfer=origin.transfer||[];origin=origin.targetOrigin??'/';}
    if(transfer.length)throw new Error('NotSupportedError: transferable message ownership');
    const bytes=native.packMessage(value);
    call('frame-post',String(origin),[id],bytes);
  }
  function proxy(id){
    if(id===selfId)return window;
    if(hasProxy(id))return getProxy(id);
    const value=new FrameProxy(createObject(null),{
      get(_,name){
        if(name==='then'||name===Symbol.toStringTag)return undefined;
        if(name==='postMessage')return (data,origin,transfer)=>send(id,data,origin,transfer);
        if(name==='window'||name==='self'||name==='frames')return value;
        if(name==='top')return proxy(0);
        if(name==='closed')return !!JSON.parse(call('frame-meta','',[id])||'{"closed":true}').closed;
        if(name==='parent')return proxy(JSON.parse(call('frame-meta','',[id])).parent);
        if(name==='length')return JSON.parse(call('frame-meta','',[id])).length||0;
        if(typeof name==='string'&&/^(0|[1-9][0-9]*)$/.test(name)){const child=call('frame-child','',[id,Number(name)]);return child>=0?proxy(child):undefined;}
        if(name==='focus'||name==='blur')return ()=>call('frame-focus','',[id,name==='focus'?1:0]);
        return reflect.get(remote(id),name);
      },
      set(_,name,value){return reflect.set(remote(id),name,value);},
      has(_,name){return reflect.has(remote(id),name);},
      ownKeys(){return reflect.ownKeys(remote(id));},
      getOwnPropertyDescriptor(_,name){const descriptor=reflect.getOwnPropertyDescriptor(remote(id),name);return descriptor?{...descriptor,configurable:true}:undefined;},
      defineProperty(_,name,descriptor){if(descriptor.configurable===false)throw new TypeError('WindowProxy properties must remain configurable');return reflect.defineProperty(remote(id),name,descriptor);},
      deleteProperty(_,name){return reflect.deleteProperty(remote(id),name);},
      getPrototypeOf(){const target=native.frameWindow(id);return target?reflect.getPrototypeOf(target):null;},
      setPrototypeOf(_,value){return reflect.setPrototypeOf(remote(id),value);},
      preventExtensions(){remote(id);return false;}
    });
    setProxy(id,value);native.frameAlias(id,value);return value;
  }
  native.frameBind(proxy);
  Object.defineProperty(document,'defaultView',{get:()=>window});
  function ensure(frame){
    const id=call('frame-ensure','',[frame.uid]);
    if(id>0){
      const generation=native.frameInitial(id);
      if(generation>0)enqueue(()=>{
        const meta=JSON.parse(call('frame-meta','',[id]));
        if(frame.isConnected&&!meta.closed&&!meta.pending&&meta.realm===generation)
          frame.dispatchEvent(new FrameEvent('load',{cancelable:false}));
      });
    }
    return id;
  }
  class HTMLIFrameElement extends HTMLElement {
    get src(){const src=this.getAttribute('src');return src===null?'':/^blob:/i.test(src.trim())?src.trim():new URL(src,document.baseURI).href;}
    set src(value){this.setAttribute('src',value);}
    get srcdoc(){return this.getAttribute('srcdoc')||'';}set srcdoc(value){this.setAttribute('srcdoc',value);}
    get contentWindow(){if(!this.isConnected)return null;const id=ensure(this);return id>0?proxy(id):null;}
    get contentDocument(){
      if(!this.isConnected)return null;
      const id=ensure(this);
      return id>0?native.frameWindow(id)?.document??null:null;
    }
  }
  // Reassigning an iframe URL starts a new navigation even if its text is
  // unchanged. Keep the base-method path equivalent to the reflected setter.
  const setAttribute=Function.prototype.call.bind(Element.prototype.setAttribute);
  const getAttribute=Function.prototype.call.bind(Element.prototype.getAttribute);
  const isFrame=Function.prototype.call.bind(Function.prototype[Symbol.hasInstance],HTMLIFrameElement);
  const lower=Function.prototype.call.bind(String.prototype.toLowerCase);
  Element.prototype.setAttribute=function(name,value){
    name=toString(name);value=toString(value);const key=lower(name);
    if(isFrame(this)&&(key==='src'||key==='srcdoc'||key==='sandbox')&&getAttribute(this,key)===value)
      call('dom-attr',key+'\n'+value,[this.uid]);
    else setAttribute(this,name,value);
  };
  class MessageEvent extends FrameEvent {
    constructor(type,init={}){super(type,{...init,bubbles:false,cancelable:false});defineProperties(this,{
      data:readonly(hasOwn(init,'data')?init.data:null),
      origin:readonly(toString(init.origin||'')),source:readonly(init.source??null),
      lastEventId:readonly(toString(init.lastEventId||'')),ports:readonly(init.ports||[])
    });}
  }
  Object.assign(globalThis,{HTMLIFrameElement,MessageEvent});
  Object.defineProperties(window,{
    parent:{get:()=>proxy(parentId)},top:{get:()=>proxy(0)},frames:{get:()=>window},
    length:{get:()=>JSON.parse(call('frame-meta','',[selfId])).length||0},
    frameElement:{get:()=>null}
  });
  for(let i=0;i<16;i++)Object.defineProperty(window,String(i),{configurable:true,get:()=>{const child=call('frame-child','',[selfId,i]);return child>=0?proxy(child):undefined;}});
  window.postMessage=(data,origin,transfer)=>send(selfId,data,origin,transfer);
  window.__frameInit=(base,n)=>{const ids=native.frameSelf();selfId=ids[0];parentId=ids[1];document.baseURI=base||document.URL;if(selfId&&window.__imageBase)window.__imageBase('',[100000+selfId*100000]);};
  window.__frameLoaded=(url,n)=>{
    const frame=getNode(n[0]),type=n[1]?'error':'load';if(frame)deliver(frame,'__frameLoaded',type,()=>new FrameEvent(type,{cancelable:false}));
  };
  window.__message=(origin,n,bytes)=>deliver(window,'__message','message',()=>new MessageEvent('message',{
    data:native.unpackMessage(bytes),origin,source:proxy(n[0])
  }));
  native.bindEventEntry('__message',window.__message);
  native.bindEventEntry('__frameLoaded',window.__frameLoaded);
};
