/* Parent installer and DOM-free dedicated-worker bootstrap. Native transport
   copies structured-clone bytes; no JS objects cross the runtime boundary. */
globalThis.__installWorkers=function(bindings){
  'use strict';
  const {native,call,objectURLInfo,Event,EventTarget,dispatchTrusted}=bindings;
  const MessageEvent=globalThis.MessageEvent;
  const states=new WeakMap(),workers=new Map(),define=Object.defineProperty;
  const get=Function.prototype.call.bind(WeakMap.prototype.get,states);
  const set=Function.prototype.call.bind(WeakMap.prototype.set,states);
  const lookup=Function.prototype.call.bind(Map.prototype.get,workers);
  const remember=Function.prototype.call.bind(Map.prototype.set,workers);
  const forget=Function.prototype.call.bind(Map.prototype.delete,workers);
  const length=Function.prototype.call.bind(Object.getOwnPropertyDescriptor(ArrayBuffer.prototype,'byteLength').get);
  const string=String,number=Number;
  const error=(name,message)=>{const e=new Error(message);e.name=name;return e;};
  const readonly=(obj,key,value)=>define(obj,key,{value,enumerable:true,configurable:false,writable:false});
  function transfer(value){const list=Array.isArray(value)?value:value?.transfer;if(list?.length)throw error('NotSupportedError','Worker transferable ownership is not supported');}
  function state(worker){const s=get(worker);if(!s)throw new TypeError('Illegal Worker receiver');return s;}
  class Worker extends EventTarget {
    constructor(url,options={}){
      super();
      if(options.type!==undefined&&options.type!=='classic')throw error('NotSupportedError','Only classic blob workers are supported');
      if(typeof objectURLInfo!=='function')throw error('NotSupportedError','Object URL registry is unavailable');
      const info=objectURLInfo(string(url));
      if(!info)throw error('SecurityError','Worker URL is unknown, revoked, or not owned by this realm');
      const size=length(info.bytes),name=string(options.name??'');
      if(size>262144)throw error('QuotaExceededError','Worker source exceeds 256 KiB');
      if(name.includes('\0')||name.length>128)throw new TypeError('Invalid worker name');
      const id=number(call('worker-create',info.url+'\n'+name,[],info.bytes));
      if(!(id>0))throw error('SecurityError','Worker creation was denied');
      set(this,{id,url:info.url,terminated:false});remember(id,this);
      this.onmessage=this.onmessageerror=this.onerror=null;
    }
    postMessage(value,options){const s=state(this);transfer(options);if(s.terminated)return;call('worker-send','',[s.id],native.packMessage(value));}
    terminate(){const s=state(this);if(s.terminated)return;call('worker-terminate','',[s.id]);s.terminated=true;forget(s.id);}
  }
  let epoch,depth=0;
  function deliver(kind,worker,build){
    if(epoch!==native.epoch){epoch=native.epoch;depth=0;}
    const outer=depth++===0;
    try{return dispatchTrusted(worker,build(),outer?kind:'');}finally{depth--;}
  }
  const onMessage=(_,n,bytes)=>{
    const worker=lookup(n[0]);if(!worker||state(worker).terminated)return;
    return deliver('__workerMessage',worker,()=>{const e=new MessageEvent('message',{data:native.unpackMessage(bytes),origin:'',source:null,ports:[]});readonly(e,'type','message');return e;});
  };
  const onError=(message,n)=>{
    const worker=lookup(n[0]);if(!worker||state(worker).terminated)return;
    const unhandled=deliver('__workerError',worker,()=>{const e=new Event('error',{cancelable:true});readonly(e,'type','error');readonly(e,'message',message);readonly(e,'filename',state(worker).url);readonly(e,'lineno',0);readonly(e,'colno',0);readonly(e,'error',null);return e;});
    if(unhandled)call('log',message,[2]);
    return unhandled;
  };
  native.bindEventEntry('__workerMessage',onMessage);native.bindEventEntry('__workerError',onError);
  globalThis.Worker=Worker;globalThis.__workerMessage=onMessage;globalThis.__workerError=onError;
};

globalThis.__workerInit=function(metadata){
  'use strict';
  const native=globalThis.__native;
  if(typeof native!=='function')throw new TypeError('Worker native binding is required');
  delete globalThis.__native;delete globalThis.__workerInit;delete globalThis.__installWorkers;
  const call=(op,text='',numbers=[],bytes)=>native(op,String(text),numbers,bytes);
  const info=JSON.parse(metadata),define=Object.defineProperty,assign=Object.assign,string=String;
  const own=(obj,key,value)=>define(obj,key,{value,enumerable:true,configurable:false,writable:false});
  const error=(name,message)=>{const e=new Error(message);e.name=name;return e;};
  const trusted=new WeakSet(),listeners=new WeakMap(),dispatching=new WeakSet(),token={};
  const hasTrust=Function.prototype.call.bind(WeakSet.prototype.has,trusted);
  const addTrust=Function.prototype.call.bind(WeakSet.prototype.add,trusted);
  const deleteTrust=Function.prototype.call.bind(WeakSet.prototype.delete,trusted);
  let closed=false,reporting=false,depth=0,eventEpoch,events=0;
  function alive(){return !closed&&call('worker-live')===1;}
  function report(e){if(closed||reporting)return;reporting=true;try{const message=string(e),stack=e?.stack;call('worker-error',stack&&!string(stack).startsWith(message)?message+'\n'+stack:stack||message);}finally{reporting=false;}}
  class Event {
    constructor(type,init={}){own(this,'type',string(type));own(this,'bubbles',false);own(this,'cancelable',!!init.cancelable);define(this,'isTrusted',{enumerable:true,get:()=>hasTrust(this)});this.defaultPrevented=false;this.target=this.currentTarget=null;this.eventPhase=0;this.stopped=false;}
    preventDefault(){if(this.cancelable)this.defaultPrevented=true;}
    stopPropagation(){}
    stopImmediatePropagation(){this.stopped=true;}
  }
  class MessageEvent extends Event {
    constructor(type,init={}){super(type,init);own(this,'data',Object.hasOwn(init,'data')?init.data:null);own(this,'origin','');own(this,'source',null);own(this,'ports',[]);}
  }
  class EventTarget {
    constructor(){listeners.set(this,new Map());}
    addEventListener(type,fn,options={}){if(!fn)return;const all=listeners.get(this);if(!all)throw new TypeError('Illegal EventTarget');type=string(type);const capture=typeof options==='boolean'?options:!!options?.capture;let list=all.get(type);if(!list)all.set(type,list=[]);if(!list.some(x=>x.fn===fn&&x.capture===capture))list.push({fn,capture,once:!!options?.once,removed:false});}
    removeEventListener(type,fn,options={}){const all=listeners.get(this);if(!all)throw new TypeError('Illegal EventTarget');const capture=typeof options==='boolean'?options:!!options?.capture;for(const e of all.get(string(type))||[])if(e.fn===fn&&e.capture===capture)e.removed=true;all.set(string(type),(all.get(string(type))||[]).filter(e=>!e.removed));}
    dispatchEvent(event,authority){
      if(!(event instanceof Event))throw new TypeError('Expected Event');
      if(eventEpoch!==native.epoch){eventEpoch=native.epoch;depth=0;events=0;}
      if(depth>=8||++events>4096)throw new RangeError('Worker event budget exceeded');
      if(dispatching.has(event))throw error('InvalidStateError','Event is already dispatching');
      if(authority===token)addTrust(event);else deleteTrust(event);
      dispatching.add(event);depth++;event.target=event.currentTarget=this;event.eventPhase=2;event.stopped=false;
      try{
        for(const entry of [...(listeners.get(this)?.get(event.type)||[])]){
          if(entry.removed||event.stopped||closed)continue;
          if(entry.once)this.removeEventListener(event.type,entry.fn,entry.capture);
          try{if(typeof entry.fn==='function')entry.fn.call(this,event);else entry.fn.handleEvent(event);}catch(e){report(e);}
        }
        if(!event.stopped&&!closed&&typeof this['on'+event.type]==='function')try{this['on'+event.type](event);}catch(e){report(e);}
        return !event.defaultPrevented;
      }finally{event.currentTarget=null;event.eventPhase=0;dispatching.delete(event);depth--;}
    }
  }
  const dispatch=Function.prototype.call.bind(EventTarget.prototype.dispatchEvent);
  listeners.set(globalThis,new Map());
  for(const name of ['addEventListener','removeEventListener','dispatchEvent'])globalThis[name]=EventTarget.prototype[name].bind(globalThis);
  assign(globalThis,{Event,MessageEvent,EventTarget});own(globalThis,'self',globalThis);
  const navigatorToken={},languages=Object.freeze(['en-US']);
  class WorkerNavigator {
    constructor(token){if(token!==navigatorToken)throw new TypeError('Illegal constructor');}
    get userAgent(){return 'SDOS Browser QuickJS';}get platform(){return 'SDOS';}
    get language(){return 'en-US';}get languages(){return languages;}get hardwareConcurrency(){return 1;}
  }
  globalThis.WorkerNavigator=WorkerNavigator;own(globalThis,'navigator',new WorkerNavigator(navigatorToken));
  own(globalThis,'name',string(info.name||''));own(globalThis,'origin',string(info.origin));
  const href=string(info.url);
  own(globalThis,'location',Object.freeze({href,origin:string(info.origin),protocol:'blob:',host:'',hostname:'',port:'',pathname:href.slice(5),search:'',hash:'',toString(){return href;}}));
  globalThis.onmessage=globalThis.onerror=null;
  globalThis.postMessage=(value,options)=>{const transfers=Array.isArray(options)?options:options?.transfer;if(transfers?.length)throw error('NotSupportedError','Worker transfer ownership is unsupported');if(alive())call('worker-post','',[],native.packMessage(value));};
  globalThis.close=()=>{if(!closed){call('worker-close');closed=true;timers.clear();}};
  globalThis.structuredClone=(value,options={})=>{if(options.transfer?.length)throw error('NotSupportedError','Transfer ownership is unsupported');return native.unpackMessage(native.packMessage(value));};
  globalThis.importScripts=()=>{throw error('NotSupportedError','Worker importScripts is not implemented');};
  globalThis.console={log:(...v)=>call('log',v.map(string).join(' '),[0]),warn:(...v)=>call('log',v.map(string).join(' '),[1]),error:(...v)=>call('log',v.map(string).join(' '),[2])};
  const started=call('now'),now=()=>((call('now')-started)>>>0);
  own(globalThis,'performance',Object.freeze({now,timeOrigin:Date.now()}));
  const timers=new Map();let nextTimer=1;
  function timer(fn,delay,args,repeat){if(typeof fn!=='function')throw error('NotSupportedError','Worker timers require functions');if(timers.size>=128)throw new RangeError('Worker timer limit');delay=Math.max(0,Math.min(2147483647,Number(delay)||0));const id=nextTimer++;timers.set(id,{fn,args,due:now()+delay,delay,repeat});return id;}
  globalThis.setTimeout=(fn,delay=0,...args)=>timer(fn,delay,args,false);
  globalThis.setInterval=(fn,delay=0,...args)=>timer(fn,delay,args,true);
  globalThis.clearTimeout=globalThis.clearInterval=id=>timers.delete(Number(id));
  const resolved=Promise.resolve(),enqueue=Promise.prototype.then.bind(resolved);
  globalThis.queueMicrotask=fn=>{if(typeof fn!=='function')throw new TypeError('Expected function');enqueue(()=>{if(alive())try{fn();}catch(e){report(e);}});};
  class TextEncoder {encode(value=''){return new Uint8Array(call('encode',string(value)));}}
  class TextDecoder {constructor(label='utf-8'){if(!/^utf-?8$/i.test(label))throw error('NotSupportedError','Only UTF-8 is supported');}decode(value=new Uint8Array(0)){if(value instanceof ArrayBuffer)return call('decode','',[],value);if(!ArrayBuffer.isView(value))throw new TypeError('Expected BufferSource');return call('decode','',[],value.buffer.slice(value.byteOffset,value.byteOffset+value.byteLength));}}
  assign(globalThis,{TextEncoder,TextDecoder});
  if(typeof globalThis.__installStreams!=='function')throw new Error('Worker streams support is unavailable');
  globalThis.__installStreams({TextEncoder,TextDecoder});delete globalThis.__installStreams;
  const alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
  globalThis.btoa=value=>{const s=string(value);let out='';for(let i=0;i<s.length;i+=3){const a=s.charCodeAt(i),b=i+1<s.length?s.charCodeAt(i+1):0,c=i+2<s.length?s.charCodeAt(i+2):0;if(a>255||b>255||c>255)throw error('InvalidCharacterError','Expected byte string');out+=alphabet[a>>2]+alphabet[((a&3)<<4)|(b>>4)]+(i+1<s.length?alphabet[((b&15)<<2)|(c>>6)]:'=')+(i+2<s.length?alphabet[c&63]:'=');}return out;};
  globalThis.atob=value=>{let s=string(value).replace(/[\t\n\f\r ]/g,'');if(s.length%4===0)s=s.replace(/==?$/,'');if(s.length%4===1||/[^A-Za-z0-9+/]/.test(s))throw error('InvalidCharacterError','Invalid base64');let out='',bits=0,count=0;for(const c of s){bits=(bits<<6)|alphabet.indexOf(c);count+=6;if(count>=8){count-=8;out+=String.fromCharCode((bits>>count)&255);}}return out;};
  if(typeof globalThis.__installCrypto!=='function')throw new Error('Worker crypto support is unavailable');
  globalThis.__installCrypto(call);delete globalThis.__installCrypto;
  const onMessage=(_,n,bytes)=>{const authority=native.takeEventTrust('__workerMessage')===true?token:undefined;if(!alive())return;const e=new MessageEvent('message',{data:native.unpackMessage(bytes)});dispatch(globalThis,e,authority);};
  native.bindEventEntry('__workerMessage',onMessage);globalThis.__workerMessage=onMessage;
  globalThis.__workerTick=()=>{if(!alive())return;const time=now();let count=0;for(const [id,t] of [...timers]){if(closed||count>=32)break;if(t.due>time||!timers.has(id))continue;count++;if(t.repeat)t.due=time+Math.max(1,t.delay);else timers.delete(id);try{t.fn(...t.args);}catch(e){report(e);}}};
};
