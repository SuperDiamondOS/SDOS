/* SDOS browser host bindings. This is not Node: no filesystem/process API is
   exported to page scripts. The C host enforces resource origins and limits. */
(() => {
'use strict';
const native = globalThis.__native;
delete globalThis.__native;
const call = (op,text='',numbers=[],bytes) => {if(op==='canvas-path'||op==='canvas-image'||op==='canvas-text'||op==='canvas-create'||op==='canvas-upload')visualDirty=true;return native(op,String(text),numbers,bytes);};
const nodes=new Map(), timers=new Map(), frames=new Map(), requests=new Map();
let nextTimer=1,nextRequest=1,now=0,loaded=false,capture=null,hidden=false,visualDirty=false;
const unsupported=name=>{throw new Error('NotSupportedError: '+name);};
let dispatchEpoch,dispatchDepth=0,dispatchCount=0,dispatchExhausted=false;
let dispatching=new WeakSet(),passiveEvents=new WeakSet();
const eventPaths=new WeakMap(),shadowRoots=new WeakMap(),shadowData=new WeakMap();
const trustedEvents=new WeakSet(),trustedDispatchToken={};
const trustHas=Function.prototype.call.bind(WeakSet.prototype.has,trustedEvents);
const trustAdd=Function.prototype.call.bind(WeakSet.prototype.add,trustedEvents);
const trustDelete=Function.prototype.call.bind(WeakSet.prototype.delete,trustedEvents);
const eventProperty=Object.defineProperty;
function domError(name,message=name){const error=new Error(message);error.name=name;return error;}
globalThis.structuredClone=function(value,options={}){
  if(!arguments.length)throw new TypeError('structuredClone requires a value');
  if(options.transfer&&Array.from(options.transfer).length)throw domError('NotSupportedError','Transfer ownership is not supported');
  return native.unpackMessage(native.packMessage(value));
};
function treeRoot(node,composed=false){const seen=new Set();while(node){if(node.nodeType===9)return node;if(seen.has(node))throw domError('HierarchyRequestError','Cyclic node tree');seen.add(node);const parent=node.parentNode||(composed?shadowData.get(node)?.host:null);if(!parent)return node;node=parent;}return null;}
function shadowIncludes(ancestor,node){const seen=new Set();while(node&&!seen.has(node)){if(node===ancestor)return true;seen.add(node);node=node.parentNode||shadowData.get(node)?.host;}return false;}
function retarget(node,observer){while(node instanceof Node){const root=treeRoot(node),data=shadowData.get(root);if(!data||shadowIncludes(root,observer))break;node=data.host;}return node;}
function closedRoots(node){const result=[],seen=new Set();if(!(node instanceof Node))return result;while(node&&node.nodeType!==9&&!seen.has(node)){seen.add(node);const data=shadowData.get(node);if(data?.mode==='closed')result.push(node);node=node.parentNode||data?.host;}return result;}
function prepareDispatch(){
  // QuickJS interrupts skip finally blocks. A new native entry must recover.
  if(dispatchEpoch!==native.epoch){dispatchEpoch=native.epoch;dispatchDepth=0;dispatching=new WeakSet();passiveEvents=new WeakSet();}
  if(!dispatchDepth){dispatchCount=0;dispatchExhausted=false;}
}
function reportEventError(error){try{console.error(errorText(error));}catch(ignored){}}
function eventBudget(){
  if(dispatchExhausted)return false;
  if(++dispatchCount<=4096)return true;
  dispatchExhausted=true;reportEventError(new RangeError('Event listener budget exceeded'));return false;
}
class Event {
  constructor(type,init={}){Object.assign(this,init);eventProperty(this,'isTrusted',{enumerable:true,configurable:false,get:()=>trustHas(this)});eventProperty(this,'timeStamp',{enumerable:true,configurable:false,writable:false,value:performanceNow()});this.type=String(type);this.bubbles=!!init.bubbles;this.composed=!!init.composed;this.cancelable=init.cancelable!==false;this.defaultPrevented=false;this.target=this.currentTarget=null;this.eventPhase=0;this.stopped=this.immediate=false;}
  composedPath(){const path=eventPaths.get(this);if(!path||!this.currentTarget)return [];const inside=path.find(entry=>entry.node===this.currentTarget)?.closed||[];return path.filter(entry=>entry.closed.every(root=>inside.includes(root))).map(entry=>entry.node);}
  preventDefault(){if(this.cancelable&&!passiveEvents.has(this))this.defaultPrevented=true;}
  stopPropagation(){this.stopped=true;}
  stopImmediatePropagation(){this.stopped=this.immediate=true;}
}
class CustomEvent extends Event {constructor(type,init={}){super(type,init);this.detail=init.detail??null;}}
class EventTarget {
  constructor(){this.listeners=new Map();}
  addEventListener(type,fn,options={}){if(!fn)return;type=String(type);const capture=typeof options==='boolean'?options:!!options?.capture;
    let list=this.listeners.get(type);if(!list)this.listeners.set(type,list=[]);
    if(!list.some(x=>x.fn===fn&&x.capture===capture))list.push({fn,capture,once:!!options?.once,passive:!!options?.passive,removed:false});
  }
  removeEventListener(type,fn,options={}){type=String(type);const capture=typeof options==='boolean'?options:!!options?.capture,list=this.listeners.get(type);if(!list)return;
    for(const entry of list)if(entry.fn===fn&&entry.capture===capture)entry.removed=true;
    const remaining=list.filter(x=>!x.removed);if(remaining.length)this.listeners.set(type,remaining);else this.listeners.delete(type);
  }
  dispatchEvent(event,token){
    if(!(event instanceof Event)||!event.type)throw new TypeError('Invalid event');
    prepareDispatch();
    if(dispatching.has(event))throw new Error('InvalidStateError: event is already dispatching');
    if(token===trustedDispatchToken)trustAdd(event);else trustDelete(event);
    if(dispatchDepth>=8)throw new RangeError('Event dispatch depth exceeded');
    dispatching.add(event);dispatchDepth++;
    event.target=this;event.stopped=event.immediate=false;
    const originalRelated=event.relatedTarget,originalRoot=this instanceof Node?treeRoot(this):null;
    let finalTarget=this,finalRelated=originalRelated;
    let clearTarget=shadowData.has(originalRoot)||(originalRelated instanceof Node&&shadowData.has(treeRoot(originalRelated)));
    try{
      // Snapshot the propagation path before callbacks can mutate the tree.
      const path=[],seen=new Set();let target=this;
      while(target){
        if(seen.has(target)||path.length>=4096){reportEventError(new RangeError('Event propagation cycle or path limit'));break;}
        seen.add(target);path.push({node:target,target:retarget(this,target),related:retarget(originalRelated,target),closed:closedRoots(target)});
        const rootData=shadowData.get(target);
        target=target===window?null:target===document?window:assignedSlot(target)||target.parentNode||(rootData&&(event.composed||target!==originalRoot)?rootData.host:null);
      }
      const last=path.at(-1);if(last){finalTarget=last.target;finalRelated=last.related;clearTarget=(finalTarget instanceof Node&&shadowData.has(treeRoot(finalTarget)))||(finalRelated instanceof Node&&shadowData.has(treeRoot(finalRelated)));}
      eventPaths.set(event,path);
      for(let i=path.length-1;i>0&&!event.stopped&&!dispatchExhausted;i--)invokePath(path[i],event,true);
      if(!event.stopped&&!dispatchExhausted){invokePath(path[0],event,true);if(!event.immediate)invokePath(path[0],event,false);}
      for(let i=1;i<path.length&&!event.stopped&&!dispatchExhausted;i++)if(event.bubbles||path[i].node===path[i].target)invokePath(path[i],event,false);
      return !event.defaultPrevented;
    }finally{event.target=clearTarget?null:finalTarget;if(originalRelated!==undefined)event.relatedTarget=clearTarget?null:finalRelated;event.currentTarget=null;event.eventPhase=0;event.stopped=event.immediate=false;eventPaths.delete(event);passiveEvents.delete(event);dispatching.delete(event);dispatchDepth--;}
  }
}
const nativeEventDispatch=Function.prototype.call.bind(EventTarget.prototype.dispatchEvent);
function dispatchTrusted(target,event,kind){
  const trusted=native.takeEventTrust?.(kind)===true;
  return nativeEventDispatch(target,event,trusted?trustedDispatchToken:undefined);
}
function invokePath(entry,event,capture){if(!entry||(entry.related!=null&&entry.target===entry.related))return;event.target=entry.target;if(entry.related!==undefined)event.relatedTarget=entry.related;event.eventPhase=entry.node===entry.target?2:capture?1:3;invokeEvent(entry.node,event,capture);}
function invokeEvent(target,event,capture){
  event.currentTarget=target;
  const list=target.listeners?.get(event.type);
  if(list)for(const entry of list.slice()){
    if(entry.removed||entry.capture!==capture)continue;
    if(!eventBudget())return;
    if(entry.once)EventTarget.prototype.removeEventListener.call(target,event.type,entry.fn,entry.capture);
    try{if(entry.passive)passiveEvents.add(event);if(typeof entry.fn==='function')entry.fn.call(target,event);else entry.fn.handleEvent(event);}
    catch(error){reportEventError(error);}finally{passiveEvents.delete(event);}
    if(event.immediate)return;
  }
  if(!capture&&!event.immediate&&!dispatchExhausted)try{
    let handler=target['on'+event.type];
    const source=target.getAttribute?.('on'+event.type);
    if(handler===undefined&&source)handler=new Function('event',source);
    if(typeof handler==='function'&&eventBudget()&&handler.call(target,event)===false)event.preventDefault();
  }catch(error){reportEventError(error);}
}
class TextEncoder {encode(value=''){return new Uint8Array(call('encode',String(value)));}}
class TextDecoder {constructor(label='utf-8'){if(!/^utf-?8$/i.test(label))unsupported('TextDecoder '+label);}decode(value=new Uint8Array()){const b=value instanceof ArrayBuffer?value:value.buffer.slice(value.byteOffset,value.byteOffset+value.byteLength);return call('decode','',[],b);}}
const decode=s=>decodeURIComponent(s.replace(/\+/g,' '));
class URLSearchParams {
  constructor(value=''){this.items=[];this.changed=()=>{};if(value instanceof URLSearchParams)this.items=value.items.map(x=>x.slice());else if(typeof value==='string'){for(const p of value.replace(/^\?/,'').split('&'))if(p){const i=p.indexOf('=');this.items.push([decode(i<0?p:p.slice(0,i)),decode(i<0?'':p.slice(i+1))]);}}else for(const [k,v] of (value[Symbol.iterator]?value:Object.entries(value)))this.append(k,v);}
  get(k){return this.items.find(x=>x[0]===String(k))?.[1]??null;}getAll(k){return this.items.filter(x=>x[0]===String(k)).map(x=>x[1]);}has(k){return this.items.some(x=>x[0]===String(k));}
  append(k,v){this.items.push([String(k),String(v)]);this.changed();}delete(k){this.items=this.items.filter(x=>x[0]!==String(k));this.changed();}
  set(k,v){k=String(k);const i=this.items.findIndex(x=>x[0]===k);this.items=this.items.filter((x,j)=>x[0]!==k||j===i);if(i<0)this.items.push([k,String(v)]);else this.items[i]=[k,String(v)];this.changed();}
  toString(){const enc=s=>encodeURIComponent(s).replace(/[!'()~]/g,c=>'%'+c.charCodeAt(0).toString(16).toUpperCase()).replace(/%20/g,'+');return this.items.map(([k,v])=>enc(k)+'='+enc(v)).join('&');}
  *entries(){yield* this.items;}*keys(){for(const x of this.items)yield x[0];}*values(){for(const x of this.items)yield x[1];}[Symbol.iterator](){return this.entries();}forEach(fn,self){for(const [k,v] of this.items)fn.call(self,v,k,this);}
}
class URL {
  constructor(input,base){let s=String(input);if(!/^[a-z][a-z0-9+.-]*:/i.test(s)){if(!base)throw new TypeError('Relative URL needs a base');const b=new URL(String(base));if(b._opaque){if(!s.startsWith('#'))throw new TypeError('Opaque URL cannot resolve relative path');s=b.href.split('#')[0]+s;}else if(s==='')s=b.origin+b.pathname+b.search;else if(s.startsWith('//'))s=b.protocol+s;else if(s.startsWith('#'))s=b.origin+b.pathname+b.search+s;else if(s.startsWith('?'))s=b.origin+b.pathname+s;else s=b.origin+(s.startsWith('/')?'':b.pathname.replace(/[^/]*$/,''))+s;}
    const m=s.match(/^([a-z][a-z0-9+.-]*:)(?:\/\/([^/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/i);if(!m)throw new TypeError('Invalid URL');
    this.protocol=m[1].toLowerCase();this._opaque=m[2]===undefined&&!/^(https?|file):$/.test(this.protocol);this.host=(m[2]||'').toLowerCase();this.hostname=this.host.replace(/:\d+$/,'');this.port=this.host.match(/:(\d+)$/)?.[1]||'';
    const parts=[];for(const p of (m[3]||'/').split('/')){if(p==='..')parts.pop();else if(p!=='.')parts.push(p);}this.pathname=parts.join('/')||'/';if(!this.pathname.startsWith('/'))this.pathname='/'+this.pathname;
    if(this._opaque)this.pathname=m[3]||'';
    this.hash=m[5]||'';this.searchParams=new URLSearchParams(m[4]||'');this._search=m[4]||'';this.searchParams.changed=()=>{const s=this.searchParams.toString();this._search=s?'?'+s:'';};
  }
  get origin(){return this._opaque?'null':this.protocol+'//'+this.host;}get search(){return this._search;}set search(s){this.searchParams=new URLSearchParams(s);this.searchParams.changed=()=>{const v=this.searchParams.toString();this._search=v?'?'+v:'';};this.searchParams.changed();}
  get href(){return (this._opaque?this.protocol:this.origin)+this.pathname+this.search+this.hash;}set href(s){Object.assign(this,new URL(s,this.href));}toString(){return this.href;}toJSON(){return this.href;}
}
function selectorParts(text,separator){const parts=[];let start=0,depth=0,quote='';for(let i=0;i<text.length;i++){const c=text[i];if(c==='\\'){i++;continue;}if(quote){if(c===quote)quote='';continue;}if(c==='"'||c==="'"){quote=c;continue;}if(c==='['||c==='(')depth++;else if(c===']'||c===')'){if(--depth<0)throw domError('SyntaxError','Invalid selector');}else if(!depth&&c===separator){parts.push(text.slice(start,i));start=i+1;}}if(depth||quote)throw domError('SyntaxError','Invalid selector');parts.push(text.slice(start));return parts;}
function compileSelector(selector){
  const groups=selectorParts(selector,',').map(group=>{
    group=group.trim();if(!group)throw domError('SyntaxError','Empty selector');
    const tokens=[],relations=[];let i=0;
    while(i<group.length){let start=i,depth=0,quote='';for(;i<group.length;i++){const c=group[i];if(c==='\\'){i++;continue;}if(quote){if(c===quote)quote='';continue;}if(c==='"'||c==="'"){quote=c;continue;}if(c==='['||c==='(')depth++;else if(c===']'||c===')')depth--;else if(!depth&&(/[\s]/.test(c)||'>+~'.includes(c)))break;}
      if(i===start)throw domError('SyntaxError','Invalid selector combinator');tokens.push(compoundSelector(group.slice(start,i)));
      if(i===group.length)break;while(/\s/.test(group[i]||'')&&i<group.length)i++;let relation=' ';if('>+~'.includes(group[i]||'\0')){relation=group[i++];while(/\s/.test(group[i]||'')&&i<group.length)i++;}if(i===group.length)throw domError('SyntaxError','Trailing selector combinator');relations.push(relation);
    }
    return {tokens,relations};
  });
  return (node,scope)=>groups.some(({tokens,relations})=>{let work=[[node,tokens.length-1]],steps=0;while(work.length){if(++steps>65536)throw new RangeError('Selector traversal limit');const [candidate,index]=work.pop();if(!candidate||!tokens[index](candidate,scope))continue;if(!index)return true;const relation=relations[index-1];if(relation==='>')work.push([candidate.parentNode,index-1]);else if(relation==='+')work.push([candidate.previousElementSibling,index-1]);else if(relation==='~'){for(let p=candidate.previousElementSibling;p;p=p.previousElementSibling)work.push([p,index-1]);}else{for(let p=candidate.parentNode;p;p=p.parentNode)work.push([p,index-1]);}}return false;});
}
function compoundSelector(text){
  const tests=[];let i=0;const ident=()=>{const m=text.slice(i).match(/^(?:[\w-]|\\.)+/);if(!m)throw domError('SyntaxError','Invalid selector identifier');i+=m[0].length;return m[0].replace(/\\(.)/g,'$1');};
  if(text[i]==='*'){tests.push(n=>n.nodeType===1);i++;}else if(/[\w-]/.test(text[i])){const tag=ident();tests.push(n=>n.nodeType===1&&(n.namespaceURI===HTML_NS?n.localName===tag.toLowerCase():n.localName===tag));}
  while(i<text.length){const kind=text[i++];if(kind==='#'||kind==='.'){const name=ident();tests.push(kind==='#'?n=>n.nodeType===1&&n.id===name:n=>n.nodeType===1&&n.classList.contains(name));}
    else if(kind==='['){let end=i,quote='';for(;end<text.length;end++){const c=text[end];if(quote){if(c===quote)quote='';}else if(c==='"'||c==="'")quote=c;else if(c===']')break;}if(end===text.length)throw domError('SyntaxError');const attr=text.slice(i,end).trim().match(/^([\w:-]+)\s*(?:([~|^$*]?=)\s*(?:"([^"]*)"|'([^']*)'|([^\s]+?))\s*([is])?)?$/);if(!attr)throw domError('SyntaxError','Invalid attribute selector');i=end+1;tests.push(n=>{if(n.nodeType!==1)return false;let value=n.getAttribute(attr[1]),wanted=attr[3]??attr[4]??attr[5];if(value===null)return false;if(!attr[2])return true;if(attr[6]==='i'){value=value.toLowerCase();wanted=wanted.toLowerCase();}switch(attr[2]){case '=':return value===wanted;case '~=':return !!wanted&&!/\s/.test(wanted)&&value.split(/\s+/).includes(wanted);case '|=':return value===wanted||value.startsWith(wanted+'-');case '^=':return !!wanted&&value.startsWith(wanted);case '$=':return !!wanted&&value.endsWith(wanted);case '*=':return !!wanted&&value.includes(wanted);}return false;});}
    else if(kind===':'){const name=ident();if(['not','is','where'].includes(name)){if(text[i++]!=='(')throw domError('SyntaxError');const start=i;let depth=1,quote='';while(i<text.length&&depth){const c=text[i++];if(quote){if(c===quote)quote='';}else if(c==='"'||c==="'")quote=c;else if(c==='(')depth++;else if(c===')')depth--;}if(depth)throw domError('SyntaxError');const inner=compileSelector(text.slice(start,i-1));tests.push((n,scope)=>name==='not'?!inner(n,scope):inner(n,scope));}else if(name==='scope')tests.push((n,scope)=>n===(scope.nodeType===9?scope.documentElement:scope));else if(name==='root')tests.push(n=>n.nodeType===1&&n.parentNode?.nodeType===9);else if(name==='first-child')tests.push(n=>n.nodeType===1&&!!n.parentNode&&!n.previousElementSibling);else if(name==='last-child')tests.push(n=>n.nodeType===1&&!!n.parentNode&&!n.nextElementSibling);else if(name==='only-child')tests.push(n=>n.nodeType===1&&!!n.parentNode&&!n.previousElementSibling&&!n.nextElementSibling);else if(name==='empty')tests.push(n=>n.nodeType===1&&!n.childNodes.some(c=>c.nodeType===1||(c.nodeType===3&&c._text.length)));else if(name==='disabled')tests.push(n=>n.nodeType===1&&n.disabled);else if(name==='checked')tests.push(n=>n.nodeType===1&&n.checked);else throw domError('SyntaxError','Unsupported selector pseudo-class: '+name);}
    else throw domError('SyntaxError','Unsupported selector syntax');
  }
  return (node,scope)=>tests.every(test=>test(node,scope));
}
const HTML_NS='http://www.w3.org/1999/xhtml',SVG_NS='http://www.w3.org/2000/svg';
const iterators=new Set(),slotCache=new WeakMap(),pendingSlots=new Set();
const iteratorCleanup=new FinalizationRegistry(ref=>iterators.delete(ref));
let slotJob=false;
const disconnectedOrder=new WeakMap();let nextDisconnectedOrder=1;
function nodeOrder(node){let order=disconnectedOrder.get(node);if(!order){order=nextDisconnectedOrder++;disconnectedOrder.set(node,order);}return order;}
function compareNodes(self,other){
  if(!(self instanceof Node)||!(other instanceof Node))throw new TypeError('Expected Node');
  if(self===other)return 0;
  const attr1=other.nodeType===2?other:null,attr2=self.nodeType===2?self:null;
  const a=attr1?attr1.ownerElement:other,b=attr2?attr2.ownerElement:self;
  if(attr1&&attr2&&a&&a===b){for(const attr of a.attributes){if(attr===attr1)return 34;if(attr===attr2)return 36;}}
  if(!a||!b||treeRoot(a)!==treeRoot(b))return 33|(nodeOrder(other)<nodeOrder(self)?2:4);
  const ap=[],bp=[];for(let n=a;n;n=n.parentNode)ap.push(n);for(let n=b;n;n=n.parentNode)bp.push(n);
  if((a!==b&&bp.includes(a)&&!attr1)||(a===b&&attr2))return 10;
  if((a!==b&&ap.includes(b)&&!attr2)||(a===b&&attr1))return 20;
  ap.reverse();bp.reverse();let i=0;while(i<ap.length&&i<bp.length&&ap[i]===bp[i])i++;
  if(i===ap.length)return 2;if(i===bp.length)return 4;
  const children=ap[i-1].childNodes;return children.indexOf(ap[i])<children.indexOf(bp[i])?2:4;
}
function subtree(root,includeRoot=false){const result=[],stack=includeRoot?[root]:root.childNodes.slice().reverse(),seen=new Set();while(stack.length){const node=stack.pop();if(seen.has(node))throw domError('HierarchyRequestError','Cyclic node tree');seen.add(node);result.push(node);for(let i=node.childNodes.length-1;i>=0;i--)stack.push(node.childNodes[i]);}return result;}
function isSlottable(node){return node.nodeType===1||node.nodeType===3;}
function assignedSlot(node){if(!node||!isSlottable(node))return null;const root=shadowRoots.get(node.parentNode);if(!root)return null;const name=node.nodeType===1?node.getAttribute('slot')||'':'';return subtree(root).find(n=>n.localName==='slot'&&n.namespaceURI===HTML_NS&&(n.getAttribute('name')||'')===name)||null;}
function assignedNodes(slot){const data=shadowData.get(treeRoot(slot));if(!data)return [];return data.host.childNodes.filter(n=>isSlottable(n)&&assignedSlot(n)===slot);}
function signalSlot(slot){pendingSlots.add(slot);if(!slotJob){slotJob=true;Promise.resolve().then(()=>{slotJob=false;const pending=[...pendingSlots];pendingSlots.clear();for(const node of pending)node.dispatchEvent(new Event('slotchange',{bubbles:true,cancelable:false}));});}}
function refreshSlots(node){const roots=new Set([shadowRoots.get(node),treeRoot(node)]);for(const root of roots){if(!shadowData.has(root))continue;for(const slot of subtree(root).filter(n=>n instanceof HTMLSlotElement)){const before=slotCache.get(slot)||[],after=assignedNodes(slot);slotCache.set(slot,after);if(before.length!==after.length||before.some((n,i)=>n!==after[i]))signalSlot(slot);}}if(node instanceof HTMLSlotElement&&!assignedNodes(node).length&&shadowData.has(treeRoot(node)))signalSlot(node);}
function checkInsert(parent,node,before){if(!(node instanceof Node))throw new TypeError('Expected Node');if(![1,9,11].includes(parent.nodeType))throw domError('HierarchyRequestError');if(before!==null&&before.parentNode!==parent)throw domError('NotFoundError');const children=node.nodeType===11?node.childNodes:[node];if(shadowData.has(node)||node.nodeType===9||shadowIncludes(node,parent))throw domError('HierarchyRequestError');for(const child of children)if(![1,3,8].includes(child.nodeType)||shadowIncludes(child,parent))throw domError('HierarchyRequestError');}
function preRemove(node){for(const ref of iterators){const iterator=ref.deref();if(!iterator){iterators.delete(ref);continue;}iterator.removing(node);}}
class Node extends EventTarget {
  constructor(name,id,type){super();this.uid=id;this.nodeType=type;this.parentNode=null;this.childNodes=[];this._text='';this._name=name;}
  get nodeName(){return this.nodeType===1?this.tagName:this._name;}
  get ownerDocument(){return this.nodeType===9?null:document;}
  get parentElement(){return this.parentNode?.nodeType===1?this.parentNode:null;}
  get children(){return this.childNodes.filter(n=>n.nodeType===1);}
  get childElementCount(){return this.children.length;}
  get firstChild(){return this.childNodes[0]||null;}get lastChild(){return this.childNodes.at(-1)||null;}
  get firstElementChild(){return this.children[0]||null;}get lastElementChild(){return this.children.at(-1)||null;}
  get nextSibling(){return this.parentNode?.childNodes[this.parentNode.childNodes.indexOf(this)+1]||null;}
  get previousSibling(){return this.parentNode?.childNodes[this.parentNode.childNodes.indexOf(this)-1]||null;}
  get nextElementSibling(){let n=this.nextSibling;while(n&&n.nodeType!==1)n=n.nextSibling;return n;}
  get previousElementSibling(){let n=this.previousSibling;while(n&&n.nodeType!==1)n=n.previousSibling;return n;}
  get isConnected(){return this.getRootNode({composed:true}).nodeType===9;}
  getRootNode(options={}){return treeRoot(this,!!options.composed);}
  get assignedSlot(){const slot=assignedSlot(this);return slot&&shadowData.get(treeRoot(slot))?.mode!=='closed'?slot:null;}
  get nodeValue(){return this.nodeType===3||this.nodeType===8?this._text:null;}set nodeValue(v){if(this.nodeType===3||this.nodeType===8)this.textContent=v??'';}
  get textContent(){if(this.nodeType===9)return null;if(this.nodeType===3||this.nodeType===8)return this._text;return subtree(this).filter(n=>n.nodeType===3).map(n=>n._text).join('');}
  set textContent(v){if(this.nodeType===9)return;v=String(v??'');if(this.nodeType===3||this.nodeType===8){if(this._text===v)return;call('dom-text',v,[this.uid]);this._text=v;return;}if(this.childNodes.length===1&&this.firstChild.nodeType===3){this.firstChild.textContent=v;return;}this.replaceChildren();if(v)this.appendChild(document.createTextNode(v));}
  hasChildNodes(){return this.childNodes.length>0;}
  contains(node){const seen=new Set();while(node&&!seen.has(node)){if(node===this)return true;seen.add(node);node=node.parentNode;}return false;}
  compareDocumentPosition(other){return compareNodes(this,other);}
  isSameNode(other){return this===other;}
  appendChild(node){return this.insertBefore(node,null);}
  insertBefore(node,before){if(before===undefined)before=null;checkInsert(this,node,before);if(node===before)return node;if(node.nodeType===11){for(const child of [...node.childNodes])this.insertBefore(child,before);return node;}
    if(node.parentNode)node.parentNode.removeChild(node);
    call(before?'dom-insert':'dom-append','',before?[this.uid,node.uid,before.uid]:[this.uid,node.uid]);
    const index=before?this.childNodes.indexOf(before):this.childNodes.length;this.childNodes.splice(index,0,node);node.parentNode=this;refreshSlots(this);return node;
  }
  removeChild(node){const index=this.childNodes.indexOf(node);if(index<0)throw domError('NotFoundError');call('dom-remove','',[node.uid]);preRemove(node);this.childNodes.splice(index,1);node.parentNode=null;refreshSlots(this);refreshSlots(node);return node;}
  replaceChild(node,old){if(old.parentNode!==this)throw domError('NotFoundError');checkInsert(this,node,old);if(node===old)return old;this.insertBefore(node,old);this.removeChild(old);return old;}
  append(...items){for(const item of items)this.appendChild(item instanceof Node?item:document.createTextNode(String(item)));}
  prepend(...items){const list=items.map(item=>item instanceof Node?item:document.createTextNode(String(item)));for(const node of list)checkInsert(this,node,null);const fragment=document.createDocumentFragment();fragment.append(...list);this.insertBefore(fragment,this.firstChild);}
  replaceChildren(...items){const list=items.map(item=>item instanceof Node?item:document.createTextNode(String(item)));for(const node of list)checkInsert(this,node,null);for(const node of [...this.childNodes])this.removeChild(node);this.append(...list);}
  remove(){if(this.parentNode)this.parentNode.removeChild(this);}
  cloneNode(deep=false){if(shadowData.has(this)||this.nodeType===9)throw domError('NotSupportedError','Cannot clone a shadow root or document');const copy=source=>{let node;if(source.nodeType===11)node=document.createDocumentFragment();else if(source.nodeType===3)node=document.createTextNode(source._text);else if(source.nodeType===8)node=document.createComment(source._text);else{node=document.createElementNS(source.namespaceURI,source.prefix?source.prefix+':'+source.localName:source.localName);for(const attr of source.attributes)node.setAttributeNS(attr.namespaceURI,attr.name,attr.value);}return node;};const clone=copy(this),pending=[[this,clone]];if(deep)while(pending.length){const [source,dest]=pending.pop();for(const child of source.childNodes){const next=copy(child);dest.appendChild(next);pending.push([child,next]);}}return clone;}
  querySelectorAll(selector){const test=compileSelector(String(selector));return subtree(this).filter(n=>n.nodeType===1&&test(n,this));}
  querySelector(selector){return this.querySelectorAll(selector)[0]||null;}
  getElementsByTagName(name){name=String(name).toLowerCase();return subtree(this).filter(n=>n.nodeType===1&&(name==='*'||n.localName.toLowerCase()===name));}
  getElementsByClassName(names){const parts=String(names).trim().split(/\s+/).filter(Boolean);return parts.length?subtree(this).filter(n=>n.nodeType===1&&parts.every(p=>n.classList.contains(p))):[];}
}
for(const [name,value] of Object.entries({ELEMENT_NODE:1,ATTRIBUTE_NODE:2,TEXT_NODE:3,CDATA_SECTION_NODE:4,PROCESSING_INSTRUCTION_NODE:7,COMMENT_NODE:8,DOCUMENT_NODE:9,DOCUMENT_TYPE_NODE:10,DOCUMENT_FRAGMENT_NODE:11}))Object.defineProperty(Node,name,{value}),Object.defineProperty(Node.prototype,name,{value});
for(const [name,value] of Object.entries({DISCONNECTED:1,PRECEDING:2,FOLLOWING:4,CONTAINS:8,CONTAINED_BY:16,IMPLEMENTATION_SPECIFIC:32}))Object.defineProperty(Node,'DOCUMENT_POSITION_'+name,{value}),Object.defineProperty(Node.prototype,'DOCUMENT_POSITION_'+name,{value});
class CharacterData extends Node {get data(){return this._text;}set data(v){this.textContent=v;}get length(){return this._text.length;}}
class Text extends CharacterData {constructor(text=''){const id=call('dom-create','#text',[1]);super('#text',id,3);nodes.set(id,this);this.textContent=text;}}
class DocumentFragment extends Node {constructor(id){if(id===undefined)id=call('dom-create','#document-fragment',[0]);super('#document-fragment',id,11);nodes.set(id,this);}getElementById(id){return subtree(this).find(n=>n.nodeType===1&&n.id===String(id))||null;}}
const shadowToken={};
class ShadowRoot extends DocumentFragment {
  constructor(token,id,host,mode){if(token!==shadowToken)throw new TypeError('Illegal constructor');super(id);shadowData.set(this,{host,mode});}
  get host(){return shadowData.get(this).host;}get mode(){return shadowData.get(this).mode;}
  get delegatesFocus(){return false;}get slotAssignment(){return 'named';}get clonable(){return false;}get serializable(){return false;}
  get activeElement(){return focusedElement&&shadowIncludes(this,focusedElement)?retarget(focusedElement,this):null;}
  get innerHTML(){return this.childNodes.map(serialize).join('');}set innerHTML(value){setHTML(this,value);}
}
class Element extends Node {
  constructor(tag,id,type=1){super(tag,id,type);this.localName=tag;this.tagName=tag.toUpperCase();this.namespaceURI=HTML_NS;this.prefix=null;this.attrs=Object.create(null);this._attrNodes=new Map();this._context=null;this._style={};
    this.style=new Proxy(this._style,{set:(o,k,v)=>{v=String(v);if(o[k]===v)return true;o[k]=v;this.setAttribute('style',Object.entries(o).map(([k,v])=>k.replace(/[A-Z]/g,c=>'-'+c.toLowerCase())+':'+v).join(';'));return true;}});
    this.dataset=new Proxy({},{get:(_,k)=>this.getAttribute('data-'+String(k).replace(/[A-Z]/g,c=>'-'+c.toLowerCase())),set:(_,k,v)=>{this.setAttribute('data-'+String(k).replace(/[A-Z]/g,c=>'-'+c.toLowerCase()),v);return true;}});
    const classes=()=>this.className.split(/\s+/).filter(Boolean);
    this.classList={contains:c=>classes().includes(c),add:(...c)=>{this.className=[...new Set([...classes(),...c])].join(' ');},remove:(...c)=>{this.className=classes().filter(x=>!c.includes(x)).join(' ');},toggle:(c,force)=>{const value=force===undefined?!this.classList.contains(c):!!force;this.classList[value?'add':'remove'](c);return value;}};
  }
  get id(){return this.attrs.id||'';}set id(v){this.setAttribute('id',v);}get lang(){return this.attrs.lang||'';}set lang(v){this.setAttribute('lang',v);}get dir(){const d=String(this.attrs.dir||'').toLowerCase();return d==='ltr'||d==='rtl'||d==='auto'?d:'';}set dir(v){this.setAttribute('dir',v);}get className(){return this.attrs.class||'';}set className(v){this.setAttribute('class',v);}
  getAttribute(k){return this.attrs[this.namespaceURI===HTML_NS?String(k).toLowerCase():String(k)]??null;}hasAttribute(k){return this.getAttribute(k)!==null;}
  setAttribute(k,v){k=attributeName(this,k);v=String(v);if(this.attrs[k]===v)return;call('dom-attr',k+'\n'+v,[this.uid]);this.attrs[k]=v;if(k==='slot'||k==='name'){refreshSlots(this);if(this.parentNode)refreshSlots(this.parentNode);}}
  removeAttribute(k){k=attributeName(this,k);if(!Object.hasOwn(this.attrs,k))return;call('dom-remove-attr',k,[this.uid]);const attr=this._attrNodes.get(k);if(attr){attr._value=this.attrs[k];attr._owner=null;this._attrNodes.delete(k);}delete this.attrs[k];if(k==='slot'||k==='name'){refreshSlots(this);if(this.parentNode)refreshSlots(this.parentNode);}}
  get attributes(){return this._attributes||(this._attributes=new NamedNodeMap(this));}
  getAttributeNames(){return Object.keys(this.attrs);}hasAttributes(){return this.getAttributeNames().length>0;}
  getAttributeNode(name){name=attributeName(this,name);if(!Object.hasOwn(this.attrs,name))return null;let attr=this._attrNodes.get(name);if(!attr){attr=new Attr(this,name);this._attrNodes.set(name,attr);}return attr;}
  setAttributeNS(namespace,name,value){const parts=namespaceName(namespace,name);this.setAttribute(name,value);const attr=this.getAttributeNode(name);attr.namespaceURI=parts.namespace;attr.localName=parts.local;attr.prefix=parts.prefix;}
  getAttributeNS(namespace,local){namespace=namespace||null;return [...this.attributes].find(attr=>attr.namespaceURI===namespace&&attr.localName===String(local))?.value??null;}
  hasAttributeNS(namespace,local){return this.getAttributeNS(namespace,local)!==null;}
  removeAttributeNS(namespace,local){const attr=[...this.attributes].find(attr=>attr.namespaceURI===(namespace||null)&&attr.localName===String(local));if(attr)this.removeAttribute(attr.name);}
  matches(s){return compileSelector(String(s))(this,this);}closest(s){const test=compileSelector(String(s));for(let n=this;n;n=n.parentElement)if(test(n,this))return n;return null;}
  get shadowRoot(){const root=shadowRoots.get(this);return root?.mode==='open'?root:null;}
  attachShadow(init){if(!init||!['open','closed'].includes(init.mode))throw new TypeError('Shadow root mode must be open or closed');const custom=/^[a-z][a-z0-9._-]*-[a-z0-9._-]*$/.test(this.localName)&&!['annotation-xml','color-profile','font-face','font-face-src','font-face-uri','font-face-format','font-face-name','missing-glyph'].includes(this.localName);if(this.namespaceURI!==HTML_NS||!(/^(article|aside|blockquote|body|div|footer|h[1-6]|header|main|nav|p|section|span)$/.test(this.localName)||custom))throw domError('NotSupportedError','Element cannot host a shadow root');if(shadowRoots.has(this))throw domError('NotSupportedError','Shadow root already attached');if(init.delegatesFocus||init.clonable||init.serializable||(init.slotAssignment!==undefined&&init.slotAssignment!=='named'))throw domError('NotSupportedError','Only named slots without delegatesFocus/clonable/serializable are implemented');const id=call('dom-create','#shadow-root',[0]);call('dom-shadow','',[this.uid,id]);const root=new ShadowRoot(shadowToken,id,this,init.mode);shadowRoots.set(this,root);return root;}
  get slot(){return this.getAttribute('slot')||'';}set slot(value){this.setAttribute('slot',value);}
  get value(){return this.attrs.value??'';}set value(v){this.setAttribute('value',v);}get disabled(){return this.hasAttribute('disabled');}set disabled(v){v?this.setAttribute('disabled',''):this.removeAttribute('disabled');}
  get hidden(){return this.hasAttribute('hidden');}set hidden(v){v?this.setAttribute('hidden',''):this.removeAttribute('hidden');}
  get width(){return Number(this.attrs.width)||(this.localName==='canvas'?300:0);}set width(v){this.setAttribute('width',Math.max(1,v|0));if(this._context)this._context.reset();}
  get height(){return Number(this.attrs.height)||(this.localName==='canvas'?150:0);}set height(v){this.setAttribute('height',Math.max(1,v|0));if(this._context)this._context.reset();}
  get clientWidth(){return this.getBoundingClientRect().width;}get clientHeight(){return this.getBoundingClientRect().height;}
  getBoundingClientRect(){const r=JSON.parse(call('dom-rect','',[this.uid])||'{}');return {x:0,y:0,left:0,top:0,width:this.width,height:this.height,...r};}
  getContext(type){if(this.localName!=='canvas'||type!=='2d')return null;return this._context||(this._context=new Context2D(this));}
  focus(){focusElement(this);}blur(){if(focusedElement===this||document.activeElement===this)focusElement(document.body);}
  click(){activate(this,new Event('click',{bubbles:true,composed:true}));}
  setPointerCapture(id){capture=this;}releasePointerCapture(id){if(capture===this){capture=null;this.dispatchEvent(new Event('lostpointercapture',{pointerId:id}));}}hasPointerCapture(){return capture===this;}
  get innerHTML(){return this.childNodes.map(serialize).join('');}set innerHTML(html){setHTML(this,html);}
  get innerText(){return renderedInnerText(this);}set innerText(value){
    if(!(this instanceof Element))throw new TypeError('Illegal Element receiver');
    const parts=String(value??'').replace(/\r\n?/g,'\n').split('\n'),fragment=document.createDocumentFragment();
    for(let i=0;i<parts.length;i++){if(i)fragment.appendChild(document.createElement('br'));if(parts[i])fragment.appendChild(document.createTextNode(parts[i]));}
    this.replaceChildren(fragment);
  }
  get outerHTML(){return serialize(this);}set outerHTML(html){const parent=this.parentNode;if(!parent)return;if(parent.nodeType===9)throw domError('NoModificationAllowedError','Cannot replace the document element');const fragment=document.createDocumentFragment();setHTML(fragment,html??'');parent.insertBefore(fragment,this);parent.removeChild(this);}
  insertAdjacentElement(where,node){const w=String(where).toLowerCase(),parent=this.parentNode;if(w==='beforebegin'){if(!parent)return null;parent.insertBefore(node,this);}else if(w==='afterbegin')this.insertBefore(node,this.firstChild);else if(w==='beforeend')this.appendChild(node);else if(w==='afterend'){if(!parent)return null;parent.insertBefore(node,this.nextSibling);}else throw domError('SyntaxError','Invalid insertAdjacent position: '+where);return node;}
  insertAdjacentHTML(where,html){const w=String(where).toLowerCase();if((w==='beforebegin'||w==='afterend')&&(!this.parentNode||this.parentNode.nodeType===9))throw domError('NoModificationAllowedError','No parent element');const fragment=document.createDocumentFragment();setHTML(fragment,html??'');this.insertAdjacentElement(w,fragment);}
  insertAdjacentText(where,text){this.insertAdjacentElement(where,document.createTextNode(String(text)));}
}
function renderedInnerText(element){
  if(!(element instanceof Element))throw new TypeError('Illegal Element receiver');
  /* Spec: an element that is not being rendered returns its text content.
     <head>, <style>, <script>, ... are display:none in every UA stylesheet;
     widgets copy CSS with styleEl.innerText = headStyle.innerText. */
  for(let node=element;node&&node.nodeType===1;node=node.parentNode)if(/^(head|style|script|template|noscript|title|meta|link|base|datalist|param|source|track)$/.test(node.localName))return element.textContent;
  if(!element.isConnected||getComputedStyle(element).display==='none')return element.textContent;
  let output='',breaks=0,visited=0;
  const append=text=>{if(!text)return;if(breaks&&output)output=output.replace(/ +$/,'')+'\n'.repeat(breaks);breaks=0;if(!output||output.endsWith('\n')||output.endsWith(' '))text=text.replace(/^ +/,'');output+=text;};
  const stack=[{node:element,visibility:'visible',whiteSpace:'normal'}];
  while(stack.length){
    if(++visited>65536)throw new RangeError('Rendered text traversal limit');
    const item=stack.pop();if(item.breaks){breaks=Math.max(breaks,item.breaks);continue;}
    const node=item.node;if(node.nodeType===3){if(item.visibility==='visible')append(/^(pre|pre-wrap|break-spaces)$/.test(item.whiteSpace)?node.data:node.data.replace(/[\t\n\r\f ]+/g,' '));continue;}
    if(node.nodeType!==1)continue;
    const style=getComputedStyle(node),display=style.display||(/^(div|p|h[1-6]|section|article|header|footer|main|li|ul|ol|pre|blockquote)$/.test(node.localName)?'block':'inline');
    if(display==='none'||node.hidden||/^(script|style|template|head)$/.test(node.localName))continue;
    const visibility=style.visibility||item.visibility,whiteSpace=style.whiteSpace||item.whiteSpace;
    if(node.localName==='br'){if(visibility==='visible'){append('\n');breaks=0;}continue;}
    const block=display!=='contents'&&!display.startsWith('inline')&&display!=='table-cell';
    const boundary=node.localName==='p'?2:block?1:0;
    if(boundary){breaks=Math.max(breaks,boundary);stack.push({breaks:boundary});}
    let children=shadowRoots.get(node)?.childNodes||node.childNodes;
    if(node instanceof HTMLSlotElement){const assigned=assignedNodes(node);if(assigned.length)children=assigned;}
    for(let i=children.length-1;i>=0;i--)stack.push({node:children[i],visibility,whiteSpace});
  }
  return output.replace(/ +$/,'');
}
function setHTML(target,html){target.replaceChildren();const stack=[target];for(const m of String(html).matchAll(/<!--[\s\S]*?-->|<\/[^>]+>|<([\w-]+)([^>]*)>|([^<]+)/g)){if(m[0].startsWith('</')){if(stack.length>1)stack.pop();}else if(m[0].startsWith('<!--'))stack.at(-1).appendChild(document.createComment(m[0].slice(4,-3)));else if(m[1]){const n=document.createElement(m[1]);for(const a of m[2].matchAll(/([\w-]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?/g))n.setAttribute(a[1],a[2]??a[3]??a[4]??'');stack.at(-1).appendChild(n);if(!/^(input|img|br|hr|meta|link)$/i.test(m[1]))stack.push(n);}else if(m[3])stack.at(-1).appendChild(document.createTextNode(m[3]));}}
function attributeName(element,name){name=String(name);if(!/^[^\s\0"'>/=]+$/.test(name))throw domError('InvalidCharacterError');return element.namespaceURI===HTML_NS?name.toLowerCase():name;}
function namespaceName(namespace,name){namespace=namespace==null||namespace===''?null:String(namespace);name=String(name);if(!/^[A-Za-z_][\w.:-]*$/.test(name))throw domError('InvalidCharacterError');const parts=name.split(':');if(parts.length>2||parts.some(part=>!part||!/^[_A-Za-z]/.test(part)))throw domError('NamespaceError');const prefix=parts.length===2?parts[0]:null,local=parts.at(-1);if((prefix&&!namespace)||(prefix==='xml'&&namespace!=='http://www.w3.org/XML/1998/namespace')||((prefix==='xmlns'||name==='xmlns')&&namespace!=='http://www.w3.org/2000/xmlns/')||(namespace==='http://www.w3.org/2000/xmlns/'&&name!=='xmlns'&&prefix!=='xmlns'))throw domError('NamespaceError');return {namespace,prefix,local};}
class Attr extends Node {
  constructor(owner,name){super(name,0,2);this._owner=owner;this.name=name;this.namespaceURI=null;this.prefix=null;this.localName=name;this._value=owner.attrs[name];}
  get ownerElement(){return this._owner;}get ownerDocument(){return document;}
  get value(){return this._owner?this._owner.attrs[this.name]:this._value;}set value(value){if(this._owner)this._owner.setAttribute(this.name,value);else this._value=String(value);}
  get nodeValue(){return this.value;}set nodeValue(value){this.value=value??'';}
  get textContent(){return this.value;}set textContent(value){this.value=value??'';}get specified(){return true;}
}
class NamedNodeMap {
  constructor(owner){this._owner=owner;return new Proxy(this,{get:(target,key,receiver)=>typeof key==='string'&&/^\d+$/.test(key)?target.item(Number(key)):Reflect.get(target,key,receiver)});}
  get length(){return Object.keys(this._owner.attrs).length;}item(index){const name=Object.keys(this._owner.attrs)[Number(index)>>>0];return name===undefined?null:this._owner.getAttributeNode(name);}
  getNamedItem(name){return this._owner.getAttributeNode(name);}getNamedItemNS(namespace,local){return [...this].find(attr=>attr.namespaceURI===(namespace||null)&&attr.localName===String(local))||null;}
  removeNamedItem(name){const attr=this.getNamedItem(name);if(!attr)throw domError('NotFoundError');this._owner.removeAttribute(name);return attr;}
  *[Symbol.iterator](){for(let i=0;i<this.length;i++)yield this.item(i);}
}
class HTMLSlotElement extends Element {
  get name(){return this.getAttribute('name')||'';}set name(value){this.setAttribute('name',value);}
  assignedNodes(options={}){if(!shadowData.has(treeRoot(this)))return [];const assigned=assignedNodes(this);if(!options.flatten)return assigned;const result=[],stack=(assigned.length?assigned:this.childNodes.filter(isSlottable)).slice().reverse();let steps=0;while(stack.length){if(++steps>65536)throw new RangeError('Slot flattening limit');const node=stack.pop();if(node instanceof HTMLSlotElement&&shadowData.has(treeRoot(node))){const children=assignedNodes(node),flat=children.length?children:node.childNodes.filter(isSlottable);for(let i=flat.length-1;i>=0;i--)stack.push(flat[i]);}else result.push(node);}return result;}
  assignedElements(options={}){return this.assignedNodes(options).filter(n=>n.nodeType===1);}
}
const NodeFilter=Object.freeze({FILTER_ACCEPT:1,FILTER_REJECT:2,FILTER_SKIP:3,SHOW_ALL:0xffffffff,SHOW_ELEMENT:1,SHOW_ATTRIBUTE:2,SHOW_TEXT:4,SHOW_CDATA_SECTION:8,SHOW_ENTITY_REFERENCE:16,SHOW_ENTITY:32,SHOW_PROCESSING_INSTRUCTION:64,SHOW_COMMENT:128,SHOW_DOCUMENT:256,SHOW_DOCUMENT_TYPE:512,SHOW_DOCUMENT_FRAGMENT:1024,SHOW_NOTATION:2048});
function following(node,root){while(node&&node!==root){if(node.nextSibling)return node.nextSibling;node=node.parentNode;}return null;}
class NodeIterator {
  constructor(root,whatToShow=NodeFilter.SHOW_ALL,filter=null){if(!(root instanceof Node))throw new TypeError('Expected Node root');this.root=root;this.whatToShow=Number(whatToShow)>>>0;this.filter=filter;this.referenceNode=root;this.pointerBeforeReferenceNode=true;this._active=false;const ref=new WeakRef(this);iterators.add(ref);iteratorCleanup.register(this,ref);}
  accept(node){if(!(this.whatToShow&(1<<(node.nodeType-1))))return false;if(!this.filter)return true;if(this._active)throw domError('InvalidStateError','Recursive node filter');this._active=true;try{return Number(typeof this.filter==='function'?this.filter(node):this.filter.acceptNode(node))===NodeFilter.FILTER_ACCEPT;}finally{this._active=false;}}
  traverse(forward){if(this._active)throw domError('InvalidStateError','Recursive node filter');let node=this.referenceNode,before=this.pointerBeforeReferenceNode;while(node){if(forward){if(before)before=false;else node=node.firstChild||following(node,this.root);}else if(!before)before=true;else if(node===this.root)return null;else if(node.previousSibling){node=node.previousSibling;while(node.lastChild)node=node.lastChild;}else node=node.parentNode;if(!node)return null;if(this.accept(node)){this.referenceNode=node;this.pointerBeforeReferenceNode=before;return node;}}return null;}
  nextNode(){return this.traverse(true);}previousNode(){return this.traverse(false);}detach(){}
  removing(node){if(node===this.root||!node.contains(this.referenceNode)||!this.root.contains(node))return;if(this.pointerBeforeReferenceNode){const next=following(node,this.root);if(next){this.referenceNode=next;return;}this.pointerBeforeReferenceNode=false;}let previous=node.previousSibling;if(previous)while(previous.lastChild)previous=previous.lastChild;this.referenceNode=previous||node.parentNode;}
}
function getComputedStyle(element,pseudo=null){if(!(element instanceof Element))throw new TypeError('Expected Element');if(pseudo)throw domError('NotSupportedError','Pseudo-element computed style');const read=()=>{const style=JSON.parse(call('dom-style','',[element.uid])||'{}');return style&&typeof style==='object'?style:{};},cssName=name=>String(name).replace(/[A-Z]/g,c=>'-'+c.toLowerCase());const get=name=>{const style=read(),key=cssName(name);return String(style[key]??style[key.replace(/-([a-z])/g,(_,c)=>c.toUpperCase())]??'');};return new Proxy({getPropertyValue:get,item:index=>Object.keys(read())[Number(index)]||''},{get:(target,key)=>key in target?target[key]:key==='length'?Object.keys(read()).length:typeof key==='string'?get(key):undefined,set:()=>{throw domError('NoModificationAllowedError');}});}
class HTMLScriptElement extends Element {
  static supports(type){return String(type)==='classic';}
  get src(){const src=this.getAttribute('src');return src===null?'':new URL(src,document.baseURI).href;}
  set src(value){this.setAttribute('src',value);}
  get text(){return this.textContent;}set text(value){this.textContent=value;}
}
class HTMLCanvasElement extends Element {}
/* <style>.sheet is how CSS-in-JS code and widgets (Cloudflare Turnstile)
   insert rules: style.sheet.insertRule(...). nodeSheet is defined with the
   CSSOM below; it is only reached after WEB.JS has finished loading. */
class HTMLStyleElement extends Element {
  get sheet(){return this.isConnected?nodeSheet(this):null;}
  get media(){return this.getAttribute('media')||'';}set media(value){this.setAttribute('media',value);}
  get type(){return this.getAttribute('type')||'';}set type(value){this.setAttribute('type',value);}
  get disabled(){return this.isConnected?nodeSheet(this).disabled:false;}set disabled(value){if(this.isConnected)nodeSheet(this).disabled=value;}
}
class HTMLDivElement extends Element {
  get align(){return this.getAttribute('align')||'';}set align(value){this.setAttribute('align',value);}
}
function anchorURL(anchor){if(!anchor.hasAttribute('href'))return null;try{return new URL(anchor.getAttribute('href'),document.baseURI);}catch(error){return null;}}
class HTMLAnchorElement extends Element {
  get href(){return anchorURL(this)?.href||this.getAttribute('href')||'';}set href(value){this.setAttribute('href',value);}
  get text(){return this.textContent;}set text(value){this.textContent=value;}
  get origin(){return anchorURL(this)?.origin||'';}
  get protocol(){return anchorURL(this)?.protocol||':';}set protocol(value){const url=anchorURL(this);if(!url)return;value=String(value).replace(/:$/,'');if(!/^[a-z][a-z0-9+.-]*$/i.test(value))return;url.protocol=value.toLowerCase()+':';this.href=url.href;}
  get host(){return anchorURL(this)?.host||'';}set host(value){const url=anchorURL(this);if(!url||url._opaque)return;value=String(value);if(!value||/[\s\/?#@]/.test(value))return;url.host=value.toLowerCase();this.href=url.href;}
  get hostname(){return anchorURL(this)?.hostname||'';}set hostname(value){const url=anchorURL(this);if(!url||url._opaque)return;value=String(value);if(!value||/[\s\/?#@]/.test(value)||(!value.startsWith('[')&&value.includes(':')))return;url.host=value.toLowerCase()+(url.port?':'+url.port:'');this.href=url.href;}
  get port(){return anchorURL(this)?.port||'';}set port(value){const url=anchorURL(this);if(!url||url._opaque)return;value=String(value);if(value!==''&&(!/^\d+$/.test(value)||Number(value)>65535))return;url.host=url.hostname+(value!==''?':'+Number(value):'');this.href=url.href;}
  get pathname(){return anchorURL(this)?.pathname||'';}set pathname(value){const url=anchorURL(this);if(!url||url._opaque)return;value=String(value);url.pathname=value.startsWith('/')?value:'/'+value;this.href=url.href;}
  get search(){return anchorURL(this)?.search||'';}set search(value){const url=anchorURL(this);if(!url)return;url.search=String(value);this.href=url.href;}
  get hash(){return anchorURL(this)?.hash||'';}set hash(value){const url=anchorURL(this);if(!url)return;value=String(value);url.hash=value&&value[0]!=='#'?'#'+value:value;this.href=url.href;}
  toString(){return this.href;}
}
for(const name of ['target','download','rel','hreflang','type','ping','name','referrerPolicy'])Object.defineProperty(HTMLAnchorElement.prototype,name,{get(){return this.getAttribute(name)||'';},set(value){this.setAttribute(name,value);}});
class HTMLFormElement extends Element {
  get elements(){const list=document.querySelectorAll('input,button,select,textarea').filter(n=>formOwner(n)===this);list.namedItem=name=>list.find(n=>n.name===name||n.id===name)||null;return list;}
  get action(){return new URL(this.getAttribute('action')||document.URL,document.baseURI).href;}set action(v){this.setAttribute('action',v);}
  get method(){return (this.getAttribute('method')||'get').toLowerCase();}set method(v){this.setAttribute('method',v);}
  get enctype(){return this.getAttribute('enctype')||'application/x-www-form-urlencoded';}set enctype(v){this.setAttribute('enctype',v);}
  checkValidity(){let valid=true;for(const field of this.elements)if(!field.checkValidity())valid=false;return valid;}
  reportValidity(){return this.checkValidity();}
  submit(){submitForm(this,null,false);}
  requestSubmit(submitter=null){
    if(submitter!==null){if(!isSubmit(submitter))throw new TypeError('Submitter is not a submit button');if(formOwner(submitter)!==this)throw new Error('NotFoundError: submitter belongs to another form');}
    submitForm(this,submitter,true);
  }
}
class HTMLInputElement extends Element {
  get form(){return formOwner(this);}get name(){return this.getAttribute('name')||'';}set name(v){this.setAttribute('name',v);}
  get type(){return (this.getAttribute('type')||(this.localName==='button'?'submit':'text')).toLowerCase();}set type(v){this.setAttribute('type',v);}
  get checked(){return this.hasAttribute('checked');}set checked(v){v?this.setAttribute('checked',''):this.removeAttribute('checked');}
  get required(){return this.hasAttribute('required');}set required(v){v?this.setAttribute('required',''):this.removeAttribute('required');}
  get readOnly(){return this.hasAttribute('readonly');}set readOnly(v){v?this.setAttribute('readonly',''):this.removeAttribute('readonly');}
  get value(){if(this.localName==='textarea')return this.attrs.value??this.textContent;if(this.localName==='select'){const options=this.querySelectorAll('option');const o=options.find(n=>n.hasAttribute('selected'))||options[0];return this.attrs.value??(o?(o.getAttribute('value')??o.textContent):'');}return this.attrs.value??((this.type==='checkbox'||this.type==='radio')?'on':'');}
  set value(v){this.setAttribute('value',v);}
  checkValidity(){if(controlDisabled(this)||this.readOnly||!this.required||this.type==='hidden')return true;const valid=this.type==='checkbox'||this.type==='radio'?this.checked:!!this.value;if(!valid)this.dispatchEvent(new Event('invalid'));return valid;}
  reportValidity(){return this.checkValidity();}
}
class HTMLButtonElement extends HTMLInputElement {}
class HTMLTextAreaElement extends HTMLInputElement {}
class HTMLSelectElement extends HTMLInputElement {}
for(const name of ['type','crossOrigin','integrity','nonce','referrerPolicy'])Object.defineProperty(HTMLScriptElement.prototype,name,{get(){return this.getAttribute(name)||'';},set(v){this.setAttribute(name,v);}});
for(const name of ['async','defer','noModule'])Object.defineProperty(HTMLScriptElement.prototype,name,{get(){return this.hasAttribute(name);},set(v){v?this.setAttribute(name,''):this.removeAttribute(name);}});
function makeElement(tag,id,type=1){if(type===11)return new DocumentFragment(id);if(type!==1){const node=new CharacterData(tag,id,type);if(type===3)Object.setPrototypeOf(node,Text.prototype);return node;}const C=tag==='iframe'&&typeof globalThis.HTMLIFrameElement==='function'?globalThis.HTMLIFrameElement:({div:HTMLDivElement,style:HTMLStyleElement,a:HTMLAnchorElement,script:HTMLScriptElement,canvas:HTMLCanvasElement,form:HTMLFormElement,input:HTMLInputElement,button:HTMLButtonElement,textarea:HTMLTextAreaElement,select:HTMLSelectElement,slot:HTMLSlotElement}[tag]||Element);return new C(tag,id,type);}
function formOwner(node){const id=node.getAttribute('form');if(id!==null){const form=document.getElementById(id);return form instanceof HTMLFormElement?form:null;}for(let p=node.parentNode;p;p=p.parentNode)if(p instanceof HTMLFormElement)return p;return null;}
function controlDisabled(node){return node.disabled||!!node.closest('fieldset[disabled]');}
function isSubmit(node){return node instanceof HTMLInputElement&&(node.localName==='button'?node.type==='submit':node.localName==='input'&&(node.type==='submit'||node.type==='image'));}
class FormData {
  constructor(form,submitter=null){this.items=[];if(form!==undefined){if(!(form instanceof HTMLFormElement))throw new TypeError('Expected form');for(const n of form.elements){if(!n.name||controlDisabled(n)||((n.type==='checkbox'||n.type==='radio')&&!n.checked))continue;if(n.localName==='button'||['submit','button','reset','image'].includes(n.type)){if(n!==submitter||!isSubmit(n))continue;}this.append(n.name,n.value);}}}
  append(k,v){this.items.push([String(k),String(v)]);}get(k){return this.items.find(x=>x[0]===String(k))?.[1]??null;}getAll(k){return this.items.filter(x=>x[0]===String(k)).map(x=>x[1]);}has(k){return this.items.some(x=>x[0]===String(k));}delete(k){this.items=this.items.filter(x=>x[0]!==String(k));}set(k,v){const i=this.items.findIndex(x=>x[0]===String(k));this.delete(k);this.items.splice(i<0?this.items.length:i,0,[String(k),String(v)]);}entries(){return this.items[Symbol.iterator]();}*keys(){for(const [k]of this.items)yield k;}*values(){for(const [,v]of this.items)yield v;}[Symbol.iterator](){return this.entries();}forEach(fn,self){for(const[k,v]of this.items)fn.call(self,v,k,this);}
}
function submitForm(form,submitter,events){
  if(form._submitting&&form._submitEpoch===native.epoch)return;form._submitting=true;form._submitEpoch=native.epoch;
  try{
    if(events){if(!form.hasAttribute('novalidate')&&!submitter?.hasAttribute('formnovalidate')&&!form.reportValidity())return;if(!form.dispatchEvent(new Event('submit',{bubbles:true,cancelable:true,submitter})))return;}
    const method=(submitter?.getAttribute('formmethod')||form.method).toLowerCase();
    const url=new URL(submitter?.getAttribute('formaction')??form.action,document.baseURI);
    const data=new URLSearchParams(new FormData(form,submitter));
    if(method==='post'){
      const enctype=submitter?.getAttribute('formenctype')||form.enctype;
      if(enctype!=='application/x-www-form-urlencoded')unsupported('Form encoding '+enctype);
      call('dom-navigate',url.href,[1],new TextEncoder().encode(data.toString()).buffer);
    }else if(method==='get'){url.search=data.toString();call('dom-navigate',url.href,[0]);}
    else unsupported('Form method '+method);
  }finally{form._submitting=false;}
}
function activate(target,event,token){
  const control=target.closest?.('button,input,a,label')||target;
  if(control instanceof HTMLInputElement&&controlDisabled(control))return;
  if(!nativeEventDispatch(target,event,token))return;
  if(isSubmit(control)&&control.form)control.form.requestSubmit(control);
  else if(control instanceof HTMLInputElement&&(control.type==='checkbox'||control.type==='radio')){control.checked=control.type==='radio'||!control.checked;nativeEventDispatch(control,new Event('input',{bubbles:true}),token);nativeEventDispatch(control,new Event('change',{bubbles:true}),token);}
  else if(control.localName==='a'&&control.hasAttribute('href'))call('dom-navigate',new URL(control.getAttribute('href'),document.baseURI).href,[0]);
  else if(control.localName==='label'){const field=document.getElementById(control.getAttribute('for'));if(field)field.focus();}
}
function implicitSubmit(field){const form=formOwner(field);if(!form)return;const button=form.elements.find(isSubmit);if(button){if(!controlDisabled(button))button.click();}else form.requestSubmit();}
function serialize(n){if(n.nodeType===3)return n._text.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');if(n.nodeType===8)return '<!--'+n._text+'-->';if(n.nodeType===11||n.nodeType===9)return n.childNodes.map(serialize).join('');const start='<'+n.localName+Object.entries(n.attrs).map(([k,v])=>' '+k+'="'+v.replace(/&/g,'&amp;').replace(/"/g,'&quot;')+'"').join('')+'>';return start+(n.namespaceURI===HTML_NS&&/^(area|base|br|col|embed|hr|img|input|link|meta|param|source|track|wbr)$/.test(n.localName)?'':n.childNodes.map(serialize).join('')+'</'+n.localName+'>');}
const window=globalThis;Object.setPrototypeOf(window,EventTarget.prototype);window.listeners=new Map();
for(const name of ['addEventListener','removeEventListener','dispatchEvent'])window[name]=EventTarget.prototype[name].bind(window);
globalThis.window=globalThis;globalThis.self=globalThis;
const documentToken={};
class Document extends Node {constructor(token){if(token!==documentToken)throw domError('NotSupportedError','Detached documents are not supported');super('#document',1,9);}}
class HTMLDocument extends Document {constructor(token){if(token!==documentToken)throw new TypeError('Illegal constructor');super(token);}}
const document=new HTMLDocument(documentToken);nodes.set(1,document);
document.createElement=tag=>{tag=String(tag).toLowerCase();const id=call('dom-create',tag,[0]);const n=makeElement(tag,id);nodes.set(id,n);return n;};
document.createElementNS=(namespace,qualified)=>{const parts=namespaceName(namespace,qualified),tag=parts.namespace===HTML_NS?parts.local.toLowerCase():parts.local,id=call('dom-create',tag,[0]);const node=parts.namespace===HTML_NS?makeElement(tag,id):new Element(tag,id);node.namespaceURI=parts.namespace;node.prefix=parts.prefix;node.tagName=parts.namespace===HTML_NS?String(qualified).toUpperCase():String(qualified);nodes.set(id,node);return node;};
document.createTextNode=text=>new Text(text);
document.createComment=text=>{const id=call('dom-create','#comment',[0]),node=new CharacterData('#comment',id,8);nodes.set(id,node);node.textContent=text;return node;};
document.createDocumentFragment=()=>new DocumentFragment();
document.createNodeIterator=(root,whatToShow,filter)=>new NodeIterator(root,whatToShow,filter);
document.getElementById=id=>document.querySelectorAll('*').find(n=>n.id===String(id))||null;
for(const name of ['createElement','createElementNS','createTextNode','createComment','createDocumentFragment','createNodeIterator','getElementById']){
  const method=document[name];delete document[name];Object.defineProperty(Document.prototype,name,{configurable:true,writable:true,value:function(...args){if(this!==document)throw new TypeError('Illegal document receiver');return method(...args);}});
}
Object.defineProperties(Document.prototype,{documentElement:{get:()=>document.querySelector('html')||document},body:{get:()=>document.querySelector('body')||document},head:{get:()=>document.querySelector('head')},scripts:{get:()=>document.getElementsByTagName('script')},forms:{get:()=>document.getElementsByTagName('form')},hidden:{get:()=>hidden},visibilityState:{get:()=>hidden?'hidden':'visible'}});
const sheetOwners=new WeakMap(),sheetsByNode=new WeakMap();
class StyleSheet {
  get ownerNode(){return sheetOwners.get(this);}
  get parentStyleSheet(){return null;}
  get type(){return 'text/css';}
  get href(){const node=this.ownerNode;return node.localName==='link'?new URL(node.getAttribute('href')||'',document.baseURI).href:null;}
  get title(){return this.ownerNode.getAttribute('title')||'';}
}
/* CSSOM rules and constructable stylesheets. The native renderer only reads
   <style> text, so every sheet is kept as top-level rule texts:
   - a <style>'s sheet rewrites that element's text on insertRule/deleteRule;
   - a constructed sheet (new CSSStyleSheet + replaceSync/replace) is shown to
     each document/shadow root that adopts it through a native-only <style>
     (not in childNodes) placed inside that root, so selectors stay scoped. */
const sheetData=new WeakMap(),sheetAdopters=new WeakMap(),adoptedData=new WeakMap();
function cssRuleTexts(text){
  text=String(text).replace(/\/\*[\s\S]*?\*\//g,'');const out=[];let depth=0,start=0,quote=null;
  for(let i=0;i<text.length;i++){const c=text[i];
    if(quote){if(c==='\\')i++;else if(c===quote)quote=null;continue;}
    if(c==='"'||c==="'"){quote=c;continue;}
    if(c==='{')depth++;
    else if(c==='}'){if(depth>0&&--depth===0){const rule=text.slice(start,i+1).trim();if(rule)out.push(rule);start=i+1;}}
    else if(c===';'&&depth===0){const rule=text.slice(start,i+1).trim();if(rule.startsWith('@'))out.push(rule);start=i+1;}
  }
  return out;
}
class CSSRule {
  constructor(text,sheet){this._text=text;this._sheet=sheet;}
  get cssText(){return this._text;}get parentStyleSheet(){return this._sheet;}get parentRule(){return null;}
  get type(){const t=this._text.toLowerCase();return t.startsWith('@media')?4:t.startsWith('@import')?3:t.startsWith('@font-face')?5:/^@(-[a-z]+-)?keyframes/.test(t)?7:t.startsWith('@supports')?12:t.startsWith('@')?0:1;}
  get selectorText(){return this.type===1?this._text.slice(0,this._text.indexOf('{')).trim():undefined;}
}
class CSSStyleSheet extends StyleSheet {
  constructor(options){super();sheetData.set(this,{rules:[],constructed:true,disabled:Boolean(options?.disabled),media:String(options?.media??'')});}
  _rules(){const owner=sheetOwners.get(this);if(owner)return owner.localName==='style'?cssRuleTexts(owner.textContent):[];return sheetData.get(this).rules.slice();}
  _store(rules){
    const owner=sheetOwners.get(this);
    if(owner){if(owner.localName!=='style')throw domError('SecurityError','Cannot modify a linked stylesheet');owner.textContent=rules.join('\n');return;}
    sheetData.get(this).rules=rules;adoptedSheetChanged(this);
  }
  get cssRules(){const list=this._rules().map(text=>new CSSRule(text,this));list.item=index=>list[index>>>0]??null;return list;}
  get rules(){return this.cssRules;}
  get ownerRule(){return null;}
  get media(){const data=sheetData.get(this),owner=sheetOwners.get(this);const text=owner?owner.getAttribute('media')||'':data.media;return {mediaText:text,length:text?1:0,item:i=>i===0&&text?text:null,toString:()=>text};}
  get disabled(){return sheetData.get(this).disabled;}
  set disabled(value){sheetData.get(this).disabled=Boolean(value);adoptedSheetChanged(this);}
  insertRule(rule,index=0){
    rule=String(rule).trim();const rules=this._rules();index=Number(index)>>>0;
    if(index>rules.length)throw domError('IndexSizeError','Rule index out of range');
    const parsed=cssRuleTexts(rule);if(parsed.length!==1)throw domError('SyntaxError',"Failed to parse the rule '"+rule+"'");
    rules.splice(index,0,parsed[0]);this._store(rules);return index;
  }
  deleteRule(index){const rules=this._rules();index=Number(index)>>>0;if(index>=rules.length)throw domError('IndexSizeError','Rule index out of range');rules.splice(index,1);this._store(rules);}
  addRule(selector='undefined',style='undefined',index){const rules=this._rules();this.insertRule(selector+'{'+style+'}',index===undefined?rules.length:index);return -1;}
  removeRule(index=0){this.deleteRule(index);}
  replaceSync(text){if(!sheetData.get(this).constructed||sheetOwners.get(this))throw domError('NotAllowedError','Only constructed stylesheets can be replaced');this._store(cssRuleTexts(String(text).replace(/@import[^;]*;/gi,'')));}
  replace(text){try{this.replaceSync(text);return Promise.resolve(this);}catch(error){return Promise.reject(error);}}
}
function renderAdopted(root){
  const data=adoptedData.get(root);if(!data)return;
  const text=data.sheets.filter(sheet=>!sheet.disabled).map(sheet=>sheetData.get(sheet).rules.join('\n')).join('\n');
  if(!data.styleId){
    if(!text)return;
    const parent=root.nodeType===9?(document.head||document.documentElement):root;if(!parent||parent.uid===undefined)return;
    data.styleId=call('dom-create','style',[0]);call('dom-append','',[parent.uid,data.styleId]);
  }
  call('dom-text',text,[data.styleId]);
}
function adoptedSheetChanged(sheet){for(const root of sheetAdopters.get(sheet)||[])renderAdopted(root);}
function setAdopted(root,value){
  if(value==null||typeof value[Symbol.iterator]!=='function')throw new TypeError("Failed to set 'adoptedStyleSheets': The provided value cannot be converted to a sequence.");
  const list=[...value];
  for(const sheet of list)if(!(sheet instanceof CSSStyleSheet)||sheetOwners.has(sheet))throw domError('NotAllowedError','Only constructed stylesheets can be adopted');
  let data=adoptedData.get(root);if(!data){data={sheets:[],styleId:0,view:null};adoptedData.set(root,data);}
  for(const sheet of data.sheets)sheetAdopters.get(sheet)?.delete(root);
  data.sheets=list;
  for(const sheet of list){let roots=sheetAdopters.get(sheet);if(!roots){roots=new Set();sheetAdopters.set(sheet,roots);}roots.add(root);}
  /* Array view: push/splice/index writes on it re-render like a real
     ObservableArray. */
  const backing=list.slice();let pending=false;
  const resync=()=>{if(pending)return;pending=true;Promise.resolve().then(()=>{pending=false;if(adoptedData.get(root)===data&&data.view===view)setAdopted(root,backing.filter(Boolean));});};
  const view=new Proxy(backing,{set(target,key,v){target[key]=v;resync();return true;},deleteProperty(target,key){delete target[key];resync();return true;}});
  data.view=view;
  renderAdopted(root);
}
const adoptedProperty={configurable:true,enumerable:true,get(){const data=adoptedData.get(this);if(!data)setAdopted(this,[]);return adoptedData.get(this).view;},set(value){setAdopted(this,value);}};
function nodeSheet(node){let sheet=sheetsByNode.get(node);if(!sheet){sheet=new CSSStyleSheet();sheetOwners.set(sheet,node);sheetsByNode.set(node,sheet);}return sheet;}
function styleSheetNodes(root){return root.querySelectorAll('style,link').filter(n=>n.localName==='style'||(n.getAttribute('rel')||'').toLowerCase().split(/\s+/).includes('stylesheet'));}
class StyleSheetList {
  constructor(root){const list=this;this._root=root;return new Proxy(list,{get(target,key,receiver){return typeof key==='string'&&/^(0|[1-9][0-9]*)$/.test(key)?target.item(Number(key))??undefined:Reflect.get(target,key,receiver);}});}
  get length(){return styleSheetNodes(this._root).length;}
  item(index){const node=styleSheetNodes(this._root)[Number(index)>>>0];return node?nodeSheet(node):null;}
  *[Symbol.iterator](){for(const node of styleSheetNodes(this._root))yield nodeSheet(node);}
}
const documentSheets=new StyleSheetList(document),shadowSheets=new WeakMap();
Object.defineProperty(ShadowRoot.prototype,'styleSheets',{get(){let list=shadowSheets.get(this);if(!list){list=new StyleSheetList(this);shadowSheets.set(this,list);}return list;}});
Object.defineProperties(Document.prototype,{
  styleSheets:{get:()=>documentSheets},
  title:{get:()=>(document.querySelector('title')?.textContent||'').replace(/[\t\n\f\r ]+/g,' ').trim(),set(value){let title=document.querySelector('title');if(!title){if(!document.head)return;title=document.createElement('title');document.head.appendChild(title);}title.textContent=String(value);}},
  // Requests currently use a no-referrer policy, including child documents.
  referrer:{get:()=>''},
  cookie:{get(){if(this!==document)throw new TypeError('Illegal document receiver');const value=call('cookie-get');if(value===-1)throw domError('SecurityError','Cookies are unavailable in an opaque document');return String(value??'');},set(value){if(this!==document)throw new TypeError('Illegal document receiver');if(call('cookie-set',String(value))===-1)throw domError('SecurityError','Cookies are unavailable in an opaque document');}}
});
Object.defineProperty(ShadowRoot.prototype,'adoptedStyleSheets',adoptedProperty);
Object.defineProperty(Document.prototype,'adoptedStyleSheets',adoptedProperty);
Object.assign(globalThis,{StyleSheet,CSSStyleSheet,StyleSheetList,CSSRule});
let focusedElement=null;
Object.defineProperty(Document.prototype,'activeElement',{get:()=>retarget(focusedElement,document),set:value=>{focusedElement=value;}});
document.readyState='loading';document.currentScript=null;
function focusElement(target){
  const previous=focusedElement;if(previous===target)return;
  focusedElement=target;call('dom-focus','',[target?.uid||0]);
  if(previous){previous.dispatchEvent(new Event('blur',{composed:true,relatedTarget:target}));previous.dispatchEvent(new Event('focusout',{bubbles:true,composed:true,relatedTarget:target}));}
  if(focusedElement===target){target.dispatchEvent(new Event('focus',{composed:true,relatedTarget:previous}));if(focusedElement===target)target.dispatchEvent(new Event('focusin',{bubbles:true,composed:true,relatedTarget:previous}));}
}
Object.assign(globalThis,{document,Document,HTMLDocument,Event,CustomEvent,EventTarget,Node,Text,DocumentFragment,ShadowRoot,NodeIterator,NodeFilter,Attr,NamedNodeMap,Element,HTMLElement:Element,HTMLDivElement,HTMLStyleElement,HTMLAnchorElement,HTMLSlotElement,HTMLCanvasElement,HTMLScriptElement,HTMLFormElement,HTMLInputElement,HTMLButtonElement,HTMLTextAreaElement,HTMLSelectElement,FormData,TextEncoder,TextDecoder,URL,URLSearchParams,getComputedStyle});
globalThis.console={log:(...a)=>call('log',a.join(' '),[0]),warn:(...a)=>call('log',a.join(' '),[1]),error:(...a)=>call('log',a.join(' '),[2])};
const globalEval=eval;
function errorText(error){let message='<unprintable error>',stack='';
  try{message=String(error);}catch(e){}
  try{if(error!=null&&error.stack!=null)stack=String(error.stack);}catch(e){}
  // QuickJS stacks contain frames without the error name/message.
  return (stack&&stack!==message&&!stack.startsWith(message+'\n')?message+'\n'+stack:stack||message).slice(0,4096);
}
function devtoolsFormat(value){let text;try{text=value instanceof Error?errorText(value):value!==null&&typeof value==='object'?JSON.stringify(value):String(value);}catch(e){}
  if(text===undefined)try{text=String(value);}catch(e){text='<unprintable>';}
  return text.slice(0,4096);
}
globalThis.__devtoolsEval=source=>{try{const value=(0,globalEval)(String(source));
  if(value!=null&&typeof value.then==='function')Promise.resolve(value).then(v=>console.log(devtoolsFormat(v)),e=>console.error(errorText(e)));
  else console.log(devtoolsFormat(value));
}catch(e){console.error(errorText(e));}};
const performanceClockOrigin=call('now'),performanceEpoch=Date.now();
const performanceEntries=[],performanceObservers=new Set();let resourceTimingLimit=250;
const performanceNow=()=>((call('now')-performanceClockOrigin)>>>0);
class PerformanceEntry {
  constructor(name,type,start,duration,extra={}){for(const [key,value] of Object.entries({name,entryType:type,startTime:start,duration,...extra}))Object.defineProperty(this,key,{value,enumerable:true});}
  toJSON(){return {...this};}
}
const performanceList=entries=>({getEntries:()=>entries.slice().sort((a,b)=>a.startTime-b.startTime),getEntriesByType:type=>entries.filter(e=>e.entryType===String(type)),getEntriesByName:(name,type)=>entries.filter(e=>e.name===String(name)&&(type===undefined||e.entryType===String(type)))});
function performanceRecord(entry){
  if(entry.entryType==='resource'&&performanceEntries.filter(e=>e.entryType==='resource').length>=resourceTimingLimit){performance.dispatchEvent(new Event('resourcetimingbufferfull'));return entry;}
  if(performanceEntries.length>=2048)performanceEntries.shift();performanceEntries.push(entry);
  for(const observer of performanceObservers)if(observer.types.has(entry.entryType))observer.enqueue(entry);
  return entry;
}
class PerformanceObserver {
  constructor(callback){if(typeof callback!=='function')throw new TypeError('Callback required');this.callback=callback;this.types=new Set();this.records=[];this.queued=false;}
  observe(options={}){
    if(options.entryTypes!==undefined&&options.type!==undefined)throw new TypeError('Use type or entryTypes');
    if(options.entryTypes===undefined&&options.type===undefined)throw new TypeError('An entry type is required');
    if(options.entryTypes!==undefined&&options.buffered!==undefined)throw new TypeError('buffered requires type');
    const types=options.type!==undefined?[String(options.type)]:Array.from(options.entryTypes,String);
    this.types=new Set(types.filter(t=>PerformanceObserver.supportedEntryTypes.includes(t)));performanceObservers.add(this);
    if(options.buffered)for(const entry of performanceEntries)if(this.types.has(entry.entryType))this.enqueue(entry);
  }
  enqueue(entry){if(this.records.length<2048)this.records.push(entry);if(this.queued)return;this.queued=true;
    Promise.resolve().then(()=>{this.queued=false;const records=this.takeRecords();if(records.length)try{this.callback(performanceList(records),this);}catch(error){console.error(errorText(error));}});
  }
  takeRecords(){const entries=this.records;this.records=[];return entries;}
  disconnect(){performanceObservers.delete(this);this.records=[];this.types.clear();}
  static get supportedEntryTypes(){return ['mark','measure','navigation','resource'];}
}
function performanceTimestamp(value,fallback){
  if(value===undefined)return fallback;
  if(typeof value==='string'){for(let i=performanceEntries.length-1;i>=0;i--)if(performanceEntries[i].entryType==='mark'&&performanceEntries[i].name===value)return performanceEntries[i].startTime;throw domError('SyntaxError','Unknown performance mark: '+value);}
  value=Number(value);if(!Number.isFinite(value)||value<0)throw new TypeError('Invalid performance timestamp');return value;
}
function performanceClear(type,name){for(let i=performanceEntries.length-1;i>=0;i--)if(performanceEntries[i].entryType===type&&(name===undefined||performanceEntries[i].name===String(name)))performanceEntries.splice(i,1);}
const performance=new EventTarget();Object.assign(performance,performanceList(performanceEntries),{
  now:performanceNow,timeOrigin:performanceEpoch,
  mark(name,options={}){name=String(name);return performanceRecord(new PerformanceEntry(name,'mark',performanceTimestamp(options.startTime,performanceNow()),0,{detail:options.detail===undefined?null:structuredClone(options.detail)}));},
  measure(name,start,end){let detail=null,duration;
    if(start&&typeof start==='object'){const options=start;if(end!==undefined)throw new TypeError('Unexpected end mark');
      if(options.start!==undefined&&options.end!==undefined&&options.duration!==undefined)throw new TypeError('Overdetermined measure');
      if(options.duration!==undefined){duration=performanceTimestamp(options.duration);if(options.start===undefined&&options.end===undefined)throw new TypeError('duration requires start or end');}
      end=performanceTimestamp(options.end,options.start!==undefined&&duration!==undefined?performanceTimestamp(options.start)+duration:performanceNow());
      start=performanceTimestamp(options.start,duration!==undefined?end-duration:0);detail=options.detail===undefined?null:structuredClone(options.detail);
    }else{start=performanceTimestamp(start,0);end=performanceTimestamp(end,performanceNow());}
    return performanceRecord(new PerformanceEntry(String(name),'measure',start,end-start,{detail}));
  },
  clearMarks:name=>performanceClear('mark',name),clearMeasures:name=>performanceClear('measure',name),clearResourceTimings:()=>performanceClear('resource'),
  setResourceTimingBufferSize(size){size=Number(size);if(!Number.isInteger(size)||size<0||size>2048)throw new TypeError('Invalid resource timing buffer size');resourceTimingLimit=size;},
  toJSON:()=>({timeOrigin:performanceEpoch})
});
Object.assign(globalThis,{performance,PerformanceEntry,PerformanceObserver});
const base64Alphabet='ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
globalThis.btoa=function(value){
  if(!arguments.length)throw new TypeError('btoa requires an argument');
  /* Native (web_engine.c): the JS loop took seconds on large payloads. */
  const out=native.btoa(String(value));
  if(out===null)throw domError('InvalidCharacterError','btoa input is not a byte string');
  return out;
};
globalThis.atob=function(value){
  if(!arguments.length)throw new TypeError('atob requires an argument');
  const out=native.atob(String(value));
  if(out===null)throw domError('InvalidCharacterError','Invalid base64 data');
  return out;
};
globalThis.setTimeout=(fn,delay=0,...args)=>{if(typeof fn!=='function')throw new TypeError('String timers disabled');if(timers.size>=1024)throw new RangeError('Timer limit');const id=nextTimer++;timers.set(id,{fn,args,due:performance.now()+Math.max(0,Number(delay)||0),delay:0});return id;};
globalThis.setInterval=(fn,delay=0,...args)=>{const id=setTimeout(fn,delay,...args);timers.get(id).delay=Math.max(1,Number(delay)||1);return id;};
globalThis.clearInterval=globalThis.clearTimeout=id=>timers.delete(id);
globalThis.requestAnimationFrame=fn=>{if(frames.size>=1024)throw new RangeError('Animation limit');const id=nextTimer++;frames.set(id,fn);return id;};globalThis.cancelAnimationFrame=id=>frames.delete(id);
globalThis.queueMicrotask=fn=>Promise.resolve().then(fn);
const headerValues=new WeakMap();
const headerName=value=>{const name=String(value).toLowerCase();if(!/^[!#$%&'*+.^_`|~0-9a-z-]+$/.test(name))throw new TypeError('Invalid header name');return name;};
const headerValue=value=>{value=String(value);if(/[\x00-\x08\x0a-\x1f\x7f]/.test(value))throw new TypeError('Invalid header value');return value.replace(/^[\t ]+|[\t ]+$/g,'');};
class Headers {
  constructor(values={}){headerValues.set(this,new Map());if(values==null)throw new TypeError('Invalid headers');
    if(typeof values[Symbol.iterator]==='function'){for(const pair of values){if(!pair||typeof pair!=='object'||typeof pair[Symbol.iterator]!=='function')throw new TypeError('Invalid header pair');const entry=Array.from(pair);if(entry.length!==2)throw new TypeError('Invalid header pair');this.append(entry[0],entry[1]);}}
    else for(const [k,v] of Object.entries(values))this.append(k,v);
  }
  get(k){return headerValues.get(this).get(headerName(k))??null;}
  set(k,v){headerValues.get(this).set(headerName(k),headerValue(v));}
  append(k,v){k=headerName(k);v=headerValue(v);const entries=headerValues.get(this);entries.set(k,entries.has(k)?entries.get(k)+', '+v:v);}
  has(k){return headerValues.get(this).has(headerName(k));}delete(k){headerValues.get(this).delete(headerName(k));}
  entries(){return headerValues.get(this).entries();}keys(){return headerValues.get(this).keys();}values(){return headerValues.get(this).values();}
  forEach(fn,self){for(const [k,v] of this)fn.call(self,v,k,this);}[Symbol.iterator](){return this.entries();}
}
let streamBindings;
class Response {constructor(body=null,options={}){this._body=body;this.status=options.status??200;this.statusText=options.statusText||'';this.url=options.url||'';this.ok=this.status>=200&&this.status<300;this.headers=new Headers(options.headers);this.bodyUsed=false;streamBindings?.initResponse(this);}async arrayBuffer(){if(this.bodyUsed)throw new TypeError('Body already used');this.bodyUsed=true;return this._body?.slice(0)||new ArrayBuffer(0);}async text(){return new TextDecoder().decode(await this.arrayBuffer());}async json(){return JSON.parse(await this.text());}clone(){if(this.bodyUsed)throw new TypeError('Body already used');return new Response(this._body,this);}}
globalThis.Headers=Headers;globalThis.Response=Response;
const forbiddenFetchHeaders=new Set(['accept-charset','accept-encoding','access-control-request-headers','access-control-request-method','connection','content-length','cookie','cookie2','date','dnt','expect','host','keep-alive','origin','permissions-policy','referer','set-cookie','set-cookie2','te','trailer','transfer-encoding','upgrade','user-agent','via','x-sdos-url','x-http-method','x-http-method-override','x-method-override']);
function fetchHeaders(values){let wire='';for(const [k,v] of new Headers(values)){
  if(forbiddenFetchHeaders.has(k)||/^(proxy-|sec-)/.test(k))throw new TypeError('Forbidden request header: '+k);
  if(/[^\t\x20-\x7e]/.test(v))throw new TypeError('Request headers must be ASCII');
  wire+=k+': '+v+'\r\n';if(wire.length>=2048)throw new RangeError('Request headers too large');
}return new TextEncoder().encode(wire).buffer;}
function fetchBody(value,headers){
  if(value==null)return new Uint8Array(0);
  let body,type='';
  if(value instanceof URLSearchParams){
    // Form encoding additionally escapes the punctuation encodeURIComponent keeps.
    const enc=s=>encodeURIComponent(s).replace(/[!'()~]/g,c=>'%'+c.charCodeAt(0).toString(16).toUpperCase()).replace(/%20/g,'+');
    body=new TextEncoder().encode([...value].map(([k,v])=>enc(k)+'='+enc(v)).join('&'));
    type='application/x-www-form-urlencoded;charset=UTF-8';
  }else if(value instanceof FormData){
    // Text controls only. Blob/File upload support is not exposed by this host.
    const boundary='----SDOSForm'+nextRequest.toString(16)+'x'+Math.floor(Math.random()*0x100000000).toString(16);
    const escape=s=>s.replace(/\r/g,'%0D').replace(/\n/g,'%0A').replace(/"/g,'%22');
    const normalize=s=>s.replace(/\r\n|\r|\n/g,'\r\n');
    let text='';for(const [name,fieldValue] of value)text+='--'+boundary+'\r\nContent-Disposition: form-data; name="'+escape(name)+'"\r\n\r\n'+normalize(fieldValue)+'\r\n';
    text+='--'+boundary+'--\r\n';body=new TextEncoder().encode(text);type='multipart/form-data; boundary='+boundary;
  }else if(value instanceof ArrayBuffer)body=new Uint8Array(value);
  else if(ArrayBuffer.isView(value))body=new Uint8Array(value.buffer,value.byteOffset,value.byteLength);
  else if(typeof value==='string'){body=new TextEncoder().encode(value);type='text/plain;charset=UTF-8';}
  else throw new TypeError('Unsupported request body; use JSON.stringify, a string, URLSearchParams or a BufferSource');
  if(body.byteLength>1048576)throw new RangeError('Request body exceeds 1 MiB');
  if(type&&!headers.has('content-type'))headers.set('content-type',type);
  return body;
}
/* Native fetch owns a copy of headers+body before returning to JS. Method 0=GET,
   1=POST, 2=PUT; redirect 0=follow, 1=error. Legacy [id] means GET/image. */
globalThis.fetch=(input,options={})=>new Promise((resolve,reject)=>{
  const parsed=new URL(String(input),document.baseURI||location.href),method=options.method===undefined?'GET':String(options.method).toUpperCase();
  if(method!=='GET'&&method!=='POST'&&method!=='PUT')throw new TypeError('NotSupportedError: fetch supports GET, POST and PUT');
  if(method==='GET'&&options.body!=null)throw new TypeError('GET requests cannot have a body');
  const redirect=options.redirect??'follow',credentials=options.credentials??'same-origin';
  if(redirect!=='follow'&&redirect!=='error')throw new TypeError('Unsupported redirect mode');
  if(!['omit','same-origin','include'].includes(credentials))throw new TypeError('Invalid credentials mode');
  if(options.signal!=null)throw new TypeError('AbortSignal is not supported');
  if(options.mode!=null&&options.mode!=='same-origin'&&options.mode!=='cors')throw new TypeError('Unsupported fetch mode');
  if(requests.size>=128)throw new RangeError('Request queue full');
  const headers=new Headers(options.headers),body=fetchBody(options.body,headers),head=new Uint8Array(fetchHeaders(headers));
  const bytes=new Uint8Array(head.length+body.length);bytes.set(head);bytes.set(body,head.length);
  parsed.hash='';const url=parsed.href,id=nextRequest++;
  requests.set(id,{resolve,reject,url,headers:new Headers(),started:performanceNow()});
  try{call('fetch',url,[id,method==='PUT'?2:method==='POST'?1:0,head.length,redirect==='error'?1:0,credentials==='omit'?1:0],bytes.buffer);}
  catch(e){requests.delete(id);reject(e);}
});
globalThis.__fetchHeaders=(text,n)=>{const q=requests.get(n[0]);if(!q)return;
  try{const headers=new Headers(),lines=String(text).split(/\r?\n/);for(let i=0;i<lines.length;i++){
    const line=lines[i];if(!line)continue;if(/^HTTP\/\d+(?:\.\d+)? [0-9]{3}(?: |$)/.test(line))continue;
    const colon=line.indexOf(':');if(colon<=0)throw new TypeError('Invalid response header');
    const name=headerName(line.slice(0,colon)),value=headerValue(line.slice(colon+1));
    if(name!=='set-cookie'&&name!=='set-cookie2'&&name!=='x-sdos-url')headers.append(name,value);
  }q.headers=headers;}catch(e){requests.delete(n[0]);q.reject(e);}
};
globalThis.__fetchDone=(url,n,bytes)=>{const q=requests.get(n[0]);if(!q)return;requests.delete(n[0]);if(n[1]<0)q.reject(new TypeError(url));else{const response=new Response(bytes||new ArrayBuffer(0),{status:n[1],url,headers:q.headers});response.redirected=!!n[2]||url!==q.url;const end=performanceNow();performanceRecord(new PerformanceEntry(q.url,'resource',q.started,end-q.started,{initiatorType:'fetch',responseEnd:end,responseStatus:n[1],decodedBodySize:bytes?.byteLength||0}));q.resolve(response);}};
globalThis.__node=(tag,n,bytes)=>{if(n[2]===9){if(nodes.get(document.uid)===document)nodes.delete(document.uid);document.uid=n[0];nodes.set(n[0],document);return;}let node=nodes.get(n[0]);if(!node){node=makeElement(tag,n[0],n[2]);nodes.set(n[0],node);}node._text=bytes?new TextDecoder().decode(bytes):'';const parent=nodes.get(n[1]);if(parent&&node.parentNode!==parent){if(node.parentNode){const i=node.parentNode.childNodes.indexOf(node);if(i>=0)node.parentNode.childNodes.splice(i,1);}node.parentNode=parent;parent.childNodes.push(node);}};
globalThis.__attribute=(text,n)=>{const node=nodes.get(n[0]),at=text.indexOf('\n');if(node)node.attrs[text.slice(0,at)]=text.slice(at+1);};
/* window.matchMedia: evaluated by the same native code as CSS @media
   (light colour scheme, fine pointer, viewport width/height). Without it,
   scripts such as Cloudflare Turnstile's theme check fell back to dark. */
class MediaQueryList{constructor(media){this.media=media;this.onchange=null;}get matches(){return Boolean(call('media-matches',this.media.replace(/^\s*@media\s*/i,'')));}addListener(){}removeListener(){}addEventListener(){}removeEventListener(){}dispatchEvent(){return false;}}
globalThis.MediaQueryList=MediaQueryList;
globalThis.matchMedia=function matchMedia(query){if(arguments.length<1)throw new TypeError("Failed to execute 'matchMedia' on 'Window': 1 argument required, but only 0 present.");return new MediaQueryList(String(query));};
/* Web Serial (navigator.serial) over SDOS USB serial adapters. requestPort()
   shows the browser's native port chooser; a page only sees ports the user
   granted. Reads poll the adapter from the event loop (never blocking it);
   streams are a minimal reader/writer subset of WHATWG Streams. 8N1 only. */
const serialKnown=new Map();
const serialLost=()=>domError('NetworkError','The device has been lost.');
class SerialPortReader{
  constructor(port){this._port=port;this._released=false;this._cancelled=false;}
  read(){
    if(this._released)return Promise.reject(new TypeError('This reader has been released'));
    const port=this._port;
    return new Promise((resolve,reject)=>{const poll=()=>{
      if(this._released||this._cancelled||!port._handle){resolve({value:undefined,done:true});return;}
      let data;try{data=call('serial-read','',[port._handle,4096]);}catch(e){reject(e);return;}
      if(typeof data==='number'){port._lost();reject(serialLost());return;}
      if(data.byteLength){resolve({value:new Uint8Array(data),done:false});return;}
      setTimeout(poll,8);};poll();});
  }
  cancel(){this._cancelled=true;return Promise.resolve();}
  releaseLock(){this._released=true;if(this._port.readable&&this._port.readable._reader===this)this._port.readable._reader=null;}
  get closed(){return Promise.resolve();}
}
class SerialReadable{
  constructor(port){this._port=port;this._reader=null;}
  get locked(){return !!this._reader;}
  getReader(){if(this._reader)throw new TypeError('ReadableStream is locked');return this._reader=new SerialPortReader(this._port);}
  cancel(){if(this._reader)this._reader._cancelled=true;return Promise.resolve();}
  async pipeTo(destination){const reader=this.getReader(),writer=destination.getWriter();
    try{for(;;){const {value,done}=await reader.read();if(done)break;await writer.write(value);}}
    finally{reader.releaseLock();writer.releaseLock();}}
  async *[Symbol.asyncIterator](){const reader=this.getReader();
    try{for(;;){const {value,done}=await reader.read();if(done)return;yield value;}}finally{reader.releaseLock();}}
}
class SerialPortWriter{
  constructor(port){this._port=port;this._released=false;this.ready=Promise.resolve();this.closed=Promise.resolve();this.desiredSize=1;}
  write(chunk){
    if(this._released)return Promise.reject(new TypeError('This writer has been released'));
    const port=this._port;if(!port._handle)return Promise.reject(domError('InvalidStateError','The port is closed.'));
    let view;
    if(chunk instanceof ArrayBuffer)view=new Uint8Array(chunk);
    else if(ArrayBuffer.isView(chunk))view=new Uint8Array(chunk.buffer,chunk.byteOffset,chunk.byteLength);
    else return Promise.reject(new TypeError('Serial writes take an ArrayBuffer or a typed array'));
    let written;try{written=call('serial-write','',[port._handle],view.slice().buffer);}catch(e){return Promise.reject(e);}
    if(written<0){port._lost();return Promise.reject(serialLost());}
    return Promise.resolve();
  }
  close(){this.releaseLock();return Promise.resolve();}
  abort(){return this.close();}
  releaseLock(){this._released=true;if(this._port.writable&&this._port.writable._writer===this)this._port.writable._writer=null;}
}
class SerialWritable{
  constructor(port){this._port=port;this._writer=null;}
  get locked(){return !!this._writer;}
  getWriter(){if(this._writer)throw new TypeError('WritableStream is locked');return this._writer=new SerialPortWriter(this._port);}
  close(){return Promise.resolve();}
  abort(){return Promise.resolve();}
}
class SerialPort extends EventTarget{
  constructor(token,vendor,product){super();this._token=token;this._vendor=vendor;this._product=product;this._handle=0;
    this.readable=null;this.writable=null;this.connected=true;this.onconnect=null;this.ondisconnect=null;}
  getInfo(){return {usbVendorId:this._vendor,usbProductId:this._product};}
  async open(options={}){
    if(this._handle)throw domError('InvalidStateError','The port is already open.');
    const baud=Number(options?.baudRate);
    if(!Number.isInteger(baud)||baud<=0)throw new TypeError('open() requires a positive integer baudRate');
    if((options.dataBits??8)!==8||(options.stopBits??1)!==1||(options.parity??'none')!=='none'||(options.flowControl??'none')!=='none')
      throw new TypeError('NotSupportedError: SDOS serial ports use 8 data bits, no parity, 1 stop bit and no flow control');
    const handle=call('serial-open','',[this._token,baud]);
    if(!(handle>0))throw domError('NetworkError','Failed to open the serial port.');
    this._handle=handle;this.readable=new SerialReadable(this);this.writable=new SerialWritable(this);
  }
  async close(){
    if(!this._handle)throw domError('InvalidStateError','The port is already closed.');
    if(this.readable?._reader)this.readable._reader._cancelled=true;
    call('serial-close','',[this._handle]);this._handle=0;this.readable=null;this.writable=null;
  }
  async setSignals(){if(!this._handle)throw domError('InvalidStateError','The port is closed.');}
  async getSignals(){if(!this._handle)throw domError('InvalidStateError','The port is closed.');
    return {dataCarrierDetect:true,clearToSend:true,ringIndicator:false,dataSetReady:true};}
  async forget(){if(this._handle)await this.close();serialKnown.delete(this._token);}
  _lost(){
    if(this._handle){try{call('serial-close','',[this._handle]);}catch(e){}this._handle=0;}
    this.readable=null;this.writable=null;if(!this.connected)return;this.connected=false;
    const event=new Event('disconnect',{bubbles:true});
    if(typeof this.ondisconnect==='function')this.ondisconnect.call(this,event);
    this.dispatchEvent(event);
    if(globalThis.navigator?.serial){if(typeof navigator.serial.ondisconnect==='function')navigator.serial.ondisconnect.call(navigator.serial,event);navigator.serial.dispatchEvent(event);}
  }
}
const serialPort=(token,vendor,product)=>{let port=serialKnown.get(token);
  if(!port){port=new SerialPort(token,vendor,product);serialKnown.set(token,port);}return port;};
class Serial extends EventTarget{
  constructor(){super();this.onconnect=null;this.ondisconnect=null;}
  async getPorts(){const ports=[];
    for(const line of String(call('serial-ports')).split('\n')){if(!line)continue;
      const [token,vendor,product]=line.split(',').map(Number);ports.push(serialPort(token,vendor,product));}
    return ports;}
  async requestPort(options={}){
    const numbers=[];
    for(const filter of options?.filters||[]){
      if(filter.usbVendorId===undefined&&filter.usbProductId!==undefined)throw new TypeError('A filter with usbProductId also needs usbVendorId');
      numbers.push(filter.usbVendorId??-1,filter.usbProductId??-1);
    }
    const token=call('serial-request','',numbers);
    if(token===-2)throw domError('NotFoundError','No USB serial adapter is connected.');
    if(!(token>0))throw domError('NotFoundError','No port selected by the user.');
    const port=(await this.getPorts()).find(p=>p._token===token);
    if(!port)throw domError('NotFoundError','The selected port was disconnected.');
    return port;
  }
}
for(const [name,value] of Object.entries({Serial,SerialPort}))Object.defineProperty(globalThis,name,{value,writable:true,configurable:true});
let serialApi=null;
const serialNavigator=()=>{if(serialApi===null){try{serialApi=call('serial-available')===1?new Serial():undefined;}catch(e){serialApi=undefined;}}return serialApi;};globalThis.__init=(url,n)=>{globalThis.location=new URL(url);document.URL=url;document.baseURI=url;globalThis.innerWidth=n[0];globalThis.innerHeight=n[1];globalThis.devicePixelRatio=1;globalThis.navigator={userAgent:'SDOS Browser QuickJS',platform:'SDOS',language:'en-US',languages:['en-US'],hardwareConcurrency:1};const serial=serialNavigator();if(serial)navigator.serial=serial;};
globalThis.__resize=(_,n)=>{if(innerWidth===n[0]&&innerHeight===n[1])return;globalThis.innerWidth=n[0];globalThis.innerHeight=n[1];dispatchTrusted(globalThis,new Event('resize',{cancelable:false}),'__resize');};
globalThis.__currentScript=(_,n)=>{document.currentScript=nodes.get(n[0])||null;};
globalThis.__fieldValue=(text,n)=>{const field=nodes.get(n[0]);if(field){field.attrs.value=text;dispatchTrusted(field,new Event('input',{bubbles:true}),'__fieldValue');}};
globalThis.__fieldFocus=(_,n)=>{const field=nodes.get(n[0]);if(field)field.focus();};
globalThis.__submitFocused=(_,n)=>{const field=nodes.get(n[0]);if(field)implicitSubmit(field);};
globalThis.__loaded=()=>{loaded=true;document.readyState='interactive';const domStart=performanceNow();document.dispatchEvent(new Event('DOMContentLoaded',{bubbles:true}));const domEnd=performanceNow();document.readyState='complete';const loadStart=performanceNow();globalThis.dispatchEvent(new Event('load'));const loadEnd=performanceNow();performanceRecord(new PerformanceEntry(document.URL,'navigation',0,loadEnd,{type:'navigate',domContentLoadedEventStart:domStart,domContentLoadedEventEnd:domEnd,loadEventStart:loadStart,loadEventEnd:loadEnd}));};
globalThis.__tick=(_,n)=>{now=((n[0]-performanceClockOrigin)>>>0);for(const [id,t] of [...timers])if(t.due<=now&&timers.has(id)){if(t.delay)t.due=now+t.delay;else timers.delete(id);try{t.fn(...t.args);}catch(e){console.error(errorText(e));}}if(!hidden){const pending=[...frames];frames.clear();for(const [id,fn] of pending)try{fn(now);}catch(e){console.error(errorText(e));}}audioTick();if(visualDirty){visualDirty=false;call('invalidate');}};
let pointerDownTarget=null;
globalThis.__input=(type,n)=>{const token=native.takeEventTrust?.('__input')===true?trustedDispatchToken:undefined;const target=capture||nodes.get(n[0])||document;const init={bubbles:true,composed:true,clientX:n[1],clientY:n[2],offsetX:n[3],offsetY:n[4],buttons:n[5],button:0,pointerId:1,pointerType:'mouse',isPrimary:true};const allowed=nativeEventDispatch(target,new Event(type,init),token);if(type==='pointerdown'){pointerDownTarget=target;const field=target.closest?.('input,button,textarea,select');if(allowed){if(field){if(!controlDisabled(field))field.focus();}else target.focus?.();}}if(type==='pointerup'){if(pointerDownTarget===target)activate(target,new Event('click',init),token);pointerDownTarget=null;}};
const heldKeys=new Set(),keyNames={Space:' ',ShiftLeft:'Shift',ShiftRight:'Shift',ControlLeft:'Control',ControlRight:'Control',AltLeft:'Alt',AltRight:'Alt',MetaLeft:'Meta',MetaRight:'Meta'};
function keyboardTarget(){
  const target=focusedElement,seen=new Set();
  for(let node=target;node&&!seen.has(node)&&seen.size<4096;node=node.parentNode||shadowData.get(node)?.host){if(node===document)return target;seen.add(node);}
  return document;
}
globalThis.__key=(code,n)=>{const token=native.takeEventTrust?.('__key')===true?trustedDispatchToken:undefined;const down=!!n[0];if(down&&hidden)return;
  const repeat=down&&(!!n[1]||heldKeys.has(code));if(down)heldKeys.add(code);else heldKeys.delete(code);
  const shiftKey=heldKeys.has('ShiftLeft')||heldKeys.has('ShiftRight');
  const key=keyNames[code]||(/^Key[A-Z]$/.test(code)?(shiftKey?code.slice(3):code.slice(3).toLowerCase()):/^Digit[0-9]$/.test(code)?code.slice(5):code);
  nativeEventDispatch(keyboardTarget(),new Event(down?'keydown':'keyup',{bubbles:true,composed:true,code,key,repeat,shiftKey,ctrlKey:heldKeys.has('ControlLeft')||heldKeys.has('ControlRight'),altKey:heldKeys.has('AltLeft')||heldKeys.has('AltRight'),metaKey:heldKeys.has('MetaLeft')||heldKeys.has('MetaRight')}),token);
};
globalThis.__visibility=(_,n)=>{const v=!!n[0];if(v!==hidden){hidden=v;
  if(v){const keys=[...heldKeys];heldKeys.clear();for(const code of keys)document.dispatchEvent(new Event('keyup',{bubbles:true,code,key:keyNames[code]||(/^Key[A-Z]$/.test(code)?code.slice(3).toLowerCase():code),repeat:false}));capture=null;}
  document.dispatchEvent(new Event('visibilitychange'));globalThis.dispatchEvent(new Event(v?'blur':'focus'));
}};
const colorNames={black:'#000000',white:'#ffffff',red:'#ff0000',green:'#008000',blue:'#0000ff',yellow:'#ffff00',transparent:'#00000000',orange:'#ffa500',gray:'#808080',grey:'#808080',purple:'#800080',cyan:'#00ffff',pink:'#ffc0cb'},colorCache=new Map();
function color(value,alpha=1){const key=String(value),cached=colorCache.get(key);if(cached)return (((Math.max(0,Math.min(255,cached[3]*alpha))|0)<<24)|cached[0]<<16|cached[1]<<8|cached[2])>>>0;let s=colorNames[key.toLowerCase()]||key,r=0,g=0,b=0,a=255;
  if(/^#[\da-f]{3,8}$/i.test(s)){s=s.slice(1);if(s.length===3||s.length===4)s=[...s].map(c=>c+c).join('');r=parseInt(s.slice(0,2),16);g=parseInt(s.slice(2,4),16);b=parseInt(s.slice(4,6),16);if(s.length===8)a=parseInt(s.slice(6,8),16);}else{const m=s.match(/^rgba?\(([^)]*)\)/);if(m){const p=m[1].split(/[,\s/]+/).filter(Boolean).map(Number);[r,g,b]=p;if(p.length>3)a=p[3]*255;}}
  if(colorCache.size>=512)colorCache.clear();colorCache.set(key,[r&255,g&255,b&255,a]);
  return (((Math.max(0,Math.min(255,a*alpha))|0)<<24)|((r&255)<<16)|((g&255)<<8)|(b&255))>>>0;
}
class Gradient {constructor(kind,coords){this.kind=kind;this.coords=coords;this.stops=[];}addColorStop(t,c){t=Number(t);if(!Number.isFinite(t)||t<0||t>1)throw new RangeError('Gradient stop');if(this.stops.length>=32)throw new RangeError('Gradient limit');this.stops.push([t,c]);this.stops.sort((a,b)=>a[0]-b[0]);}}
const multiply=(a,b)=>[a[0]*b[0]+a[2]*b[1],a[1]*b[0]+a[3]*b[1],a[0]*b[2]+a[2]*b[3],a[1]*b[2]+a[3]*b[3],a[0]*b[4]+a[2]*b[5]+a[4],a[1]*b[4]+a[3]*b[5]+a[5]];
class Context2D {
  constructor(canvas){this.canvas=canvas;this.reset();}
  reset(){this.fillStyle=this.strokeStyle='#000000';this.lineWidth=1;this.globalAlpha=1;this.font='10px monospace';this.textAlign='start';this.textBaseline='alphabetic';this.matrix=[1,0,0,1,0,0];this.stack=[];this.path=[];this.subpaths=[];call('canvas-create','',[this.canvas.uid,this.canvas.width,this.canvas.height]);}
  point(x,y){const m=this.matrix;return [m[0]*x+m[2]*y+m[4],m[1]*x+m[3]*y+m[5]];}
  save(){if(this.stack.length>=32)throw new RangeError('Canvas state depth');this.stack.push({fillStyle:this.fillStyle,strokeStyle:this.strokeStyle,lineWidth:this.lineWidth,globalAlpha:this.globalAlpha,font:this.font,textAlign:this.textAlign,textBaseline:this.textBaseline,matrix:this.matrix.slice()});call('canvas-save','',[this.canvas.uid]);}
  restore(){if(this.stack.length){Object.assign(this,this.stack.pop());call('canvas-restore','',[this.canvas.uid]);}}
  translate(x,y){this.matrix=multiply(this.matrix,[1,0,0,1,x,y]);}scale(x,y){this.matrix=multiply(this.matrix,[x,0,0,y,0,0]);}rotate(t){this.matrix=multiply(this.matrix,[Math.cos(t),Math.sin(t),-Math.sin(t),Math.cos(t),0,0]);}
  transform(...m){this.matrix=multiply(this.matrix,m);}setTransform(...m){this.matrix=m.length?m:[1,0,0,1,0,0];}resetTransform(){this.setTransform();}
  beginPath(){this.path=[];this.subpaths=[];}moveTo(x,y){if(this.path.length)this.subpaths.push(this.path);this.path=this.point(x,y);}lineTo(x,y){if(this.path.length>=4096)throw new RangeError('Canvas path limit');this.path.push(...this.point(x,y));}
  closePath(){if(this.path.length>=2)this.path.push(this.path[0],this.path[1]);}
  rect(x,y,w,h){this.moveTo(x,y);this.lineTo(x+w,y);this.lineTo(x+w,y+h);this.lineTo(x,y+h);this.closePath();}
  arc(x,y,r,start,end,ccw=false){this.ellipse(x,y,r,r,0,start,end,ccw);}
  arcTo(x1,y1,x2,y2,r){
    if(![x1,y1,x2,y2,r].every(Number.isFinite))return;
    if(r<0)throw new RangeError('Negative radius');
    if(this.path.length<2)return this.moveTo(x1,y1);
    // The existing point is in device space; tangent construction uses user space.
    const m=this.matrix,det=m[0]*m[3]-m[1]*m[2];if(!det)return;
    const px=this.path.at(-2)-m[4],py=this.path.at(-1)-m[5];
    let ux=(px*m[3]-py*m[2])/det-x1,uy=(py*m[0]-px*m[1])/det-y1,vx=x2-x1,vy=y2-y1;
    const ul=Math.hypot(ux,uy),vl=Math.hypot(vx,vy);
    if(!ul||!vl||!r)return this.lineTo(x1,y1);
    ux/=ul;uy/=ul;vx/=vl;vy/=vl;
    const cross=ux*vy-uy*vx,dot=Math.max(-1,Math.min(1,ux*vx+uy*vy));
    if(Math.abs(cross)<1e-12)return this.lineTo(x1,y1);
    const length=r*(1+dot)/Math.abs(cross),tx=x1+ux*length,ty=y1+uy*length;
    const sign=cross<0?-1:1,cx=tx-uy*r*sign,cy=ty+ux*r*sign;
    this.lineTo(tx,ty);
    this.arc(cx,cy,r,Math.atan2(ty-cy,tx-cx),Math.atan2(y1+vy*length-cy,x1+vx*length-cx),cross>0);
  }
  ellipse(x,y,rx,ry,rot,start,end,ccw=false){if(rx<0||ry<0)throw new RangeError('Negative radius');let span=end-start;if(!ccw){if(span>=Math.PI*2)span=Math.PI*2;else while(span<0)span+=Math.PI*2;}else{if(span<=-Math.PI*2)span=-Math.PI*2;else while(span>0)span-=Math.PI*2;}const steps=Math.max(2,Math.min(128,Math.ceil(Math.abs(span)*Math.sqrt(Math.max(rx,ry)))));for(let i=0;i<=steps;i++){const t=start+span*i/steps,px=x+Math.cos(t)*rx*Math.cos(rot)-Math.sin(t)*ry*Math.sin(rot),py=y+Math.cos(t)*rx*Math.sin(rot)+Math.sin(t)*ry*Math.cos(rot);this.lineTo(px,py);}}
  quadraticCurveTo(cx,cy,x,y){const a=this.path.slice(-2),b=this.point(cx,cy),c=this.point(x,y);if(a.length<2)return this.moveTo(x,y);for(let i=1;i<=20;i++){const t=i/20,u=1-t;this.path.push(u*u*a[0]+2*u*t*b[0]+t*t*c[0],u*u*a[1]+2*u*t*b[1]+t*t*c[1]);}}
  bezierCurveTo(x1,y1,x2,y2,x,y){const a=this.path.slice(-2),b=this.point(x1,y1),c=this.point(x2,y2),d=this.point(x,y);if(a.length<2)return this.moveTo(x,y);for(let i=1;i<=24;i++){const t=i/24,u=1-t;this.path.push(u*u*u*a[0]+3*u*u*t*b[0]+3*u*t*t*c[0]+t*t*t*d[0],u*u*u*a[1]+3*u*u*t*b[1]+3*u*t*t*c[1]+t*t*t*d[1]);}}
  roundRect(x,y,w,h,r=0){r=Math.min(Math.abs(w)/2,Math.abs(h)/2,Number(Array.isArray(r)?r[0]:r)||0);this.moveTo(x+r,y);this.lineTo(x+w-r,y);this.quadraticCurveTo(x+w,y,x+w,y+r);this.lineTo(x+w,y+h-r);this.quadraticCurveTo(x+w,y+h,x+w-r,y+h);this.lineTo(x+r,y+h);this.quadraticCurveTo(x,y+h,x,y+h-r);this.lineTo(x,y+r);this.quadraticCurveTo(x,y,x+r,y);this.closePath();}
  paint(mode,style){let kind=0,coords=[0,0,0,0,0,0],stops=[[0,color(style,this.globalAlpha)]];if(style instanceof Gradient){kind=style.kind;coords=style.coords;stops=style.stops.map(([p,c])=>[p,color(c,this.globalAlpha)]);if(!stops.length)stops=[[0,0]];}
    const width=this.lineWidth*Math.sqrt(Math.abs(this.matrix[0]*this.matrix[3]-this.matrix[1]*this.matrix[2]));
    for(const path of [...this.subpaths,this.path])if(path.length>=4)call('canvas-path','',[this.canvas.uid,mode,width,kind,...coords,stops.length,...stops.flat(),...path]);
  }
  fill(){this.paint(0,this.fillStyle);}stroke(){this.paint(1,this.strokeStyle);}clip(){this.paint(3,'#000');}
  fillRect(x,y,w,h){this.rectangle(0,x,y,w,h);}strokeRect(x,y,w,h){this.rectangle(1,x,y,w,h);}clearRect(x,y,w,h){this.rectangle(2,x,y,w,h);}
  rectangle(mode,x,y,w,h){const old=this.path,paths=this.subpaths;this.beginPath();this.rect(x,y,w,h);this.paint(mode,mode===1?this.strokeStyle:this.fillStyle);this.path=old;this.subpaths=paths;}
  createLinearGradient(x0,y0,x1,y1){return new Gradient(1,[...this.point(x0,y0),...this.point(x1,y1),0,0]);}
  createRadialGradient(x0,y0,r0,x1,y1,r1){const m=this.matrix,s=Math.sqrt(Math.abs(m[0]*m[3]-m[1]*m[2]));return new Gradient(2,[...this.point(x0,y0),r0*s,...this.point(x1,y1),r1*s]);}
  measureText(s){const size=Number(this.font.match(/([\d.]+)px/)?.[1]||10);let cells=0;for(const ch of String(s)){const cp=ch.codePointAt(0);if(cp===0x200b||cp===0x200c||cp===0x200d||cp===0xfeff||(cp>=0xfe00&&cp<=0xfe0f)||(cp>=0xe0100&&cp<=0xe01ef))continue;cells++;}return {width:cells*8*Math.min(16,Math.max(1,Math.round(size/8))),actualBoundingBoxAscent:size,actualBoundingBoxDescent:0};}
  fillText(s,x,y){const size=Number(this.font.match(/([\d.]+)px/)?.[1]||10);call('canvas-text',String(s),[this.canvas.uid,...this.point(x,y),Math.max(1,Math.round(size/8)),color(this.fillStyle,this.globalAlpha),this.textAlign==='center'?1:/right|end/.test(this.textAlign)?2:0,this.textBaseline==='middle'?1:/top|hanging/.test(this.textBaseline)?2:0]);}
  strokeText(...args){this.fillText(...args);}setLineDash(values){if(values.some(v=>v<0))throw new RangeError('Negative dash');this.dashes=values.slice();}getLineDash(){return (this.dashes||[]).slice();}
  drawImage(image,...args){if(!image.complete&&!(image instanceof Element))return;const id=image.uid;if(!id)return;let sx=0,sy=0,sw=image.naturalWidth||image.width,sh=image.naturalHeight||image.height,dx,dy,dw=sw,dh=sh;if(args.length===2)[dx,dy]=args;else if(args.length===4)[dx,dy,dw,dh]=args;else if(args.length===8)[sx,sy,sw,sh,dx,dy,dw,dh]=args;else throw new TypeError('drawImage arguments');call('canvas-image','',[this.canvas.uid,id,sx,sy,sw,sh,dx,dy,dw,dh,...this.matrix,this.globalAlpha]);}
}
let nextImage=100000;const images=new Map();
globalThis.__imageBase=(_,n)=>{const base=n[0];if(!Number.isInteger(base)||base<100000||base>=1000000000||images.size)throw new RangeError('Invalid image ID base');nextImage=base;};
class Image extends EventTarget {constructor(w=0,h=0){super();this.uid=nextImage++;this.width=w;this.height=h;this.naturalWidth=this.naturalHeight=0;this.complete=false;images.set(this.uid,this);}set src(value){this._src=new URL(value,document.baseURI||location.href).href;this.complete=false;call('image',this._src,[this.uid]);}get src(){return this._src||'';}decode(){return new Promise((resolve,reject)=>{const ready=()=>{try{call('image-prepare','',[this.uid]);resolve();}catch(e){reject(e);}};if(this.complete)ready();else{this.addEventListener('load',ready,{once:true});this.addEventListener('error',reject,{once:true});}});}}
globalThis.Image=Image;
globalThis.__imageDone=(message,n,bytes)=>{const image=images.get(n[0]);if(!image)return;if(n[1]<1){image.dispatchEvent(new Event('error',{message}));return;}image.naturalWidth=n[1];image.naturalHeight=n[2];if(!image.width)image.width=n[1];if(!image.height)image.height=n[2];if(!n[3]){call('canvas-create','',[image.uid,n[1],n[2]]);call('canvas-upload','',[image.uid],bytes);}image.complete=true;image.dispatchEvent(new Event('load'));};
class AudioParam {constructor(value){this.value=value;this.events=[];}setValueAtTime(v,t){this.events.push({v,t,type:0});return this;}linearRampToValueAtTime(v,t){this.events.push({v,t,type:1});return this;}exponentialRampToValueAtTime(v,t){if(v<=0)throw new RangeError('Exponential ramp');this.events.push({v,t,type:2});return this;}cancelScheduledValues(t){this.events=this.events.filter(e=>e.t<t);return this;}at(t){let value=this.value,start=0;for(const e of this.events){if(t<e.t){const f=Math.max(0,Math.min(1,(t-start)/(e.t-start)));return e.type===1?value+(e.v-value)*f:e.type===2&&value>0?value*Math.pow(e.v/value,f):value;}value=e.v;start=e.t;}return value;}}
class AudioNode {constructor(ctx){this.context=ctx;this.outputs=[];}connect(node){this.outputs.push(node);return node;}disconnect(){this.outputs=[];}level(t,seen=new Set()){if(seen.has(this))return 0;seen.add(this);if(this===this.context.destination)return 1;const gain=this.gain?this.gain.at(t):1;return gain*this.outputs.reduce((v,n)=>v+n.level(t,new Set(seen)),0);}}
class AudioBuffer {constructor(channels,length,rate){this.numberOfChannels=channels;this.length=length;this.sampleRate=rate;this.duration=length/rate;this.channels=Array.from({length:channels},()=>new Float32Array(length));}getChannelData(c){if(!this.channels[c])throw new RangeError('Audio channel');return this.channels[c];}copyToChannel(data,c,offset=0){this.getChannelData(c).set(data.subarray(0,this.length-offset),offset);}}
const contexts=[];
class AudioContext {
  constructor(){const rate=call('audio-open');this.hasOutput=rate>0;this.sampleRate=rate>=8000?rate:22050;this.state='running';this.origin=performance.now()/1000;this.rendered=0;this.nodes=[];this.destination=new AudioNode(this);contexts.push(this);}
  get currentTime(){return Math.max(0,performance.now()/1000-this.origin);}
  createGain(){const n=new AudioNode(this);n.gain=new AudioParam(1);return n;}
  source(buffer){const n=new AudioNode(this);n.type='sine';n.frequency=new AudioParam(440);n.detune=new AudioParam(0);n.playbackRate=new AudioParam(1);n.buffer=buffer;n.loop=false;n.startTime=Infinity;n.stopTime=Infinity;n.start=(t=0,offset=0,duration)=>{if(n.started)throw new Error('InvalidStateError');n.started=true;n.startTime=Math.max(t,this.currentTime);n.offset=offset;if(duration!==undefined)n.stopTime=n.startTime+duration;this.nodes.push(n);};n.stop=(t=0)=>{n.stopTime=Math.max(t,this.currentTime);};return n;}
  createOscillator(){return this.source(null);}createBufferSource(){return this.source(undefined);}createBuffer(c,n,r){if(c<1||c>2||n<0||n>8000000||r<8000||r>192000)throw new RangeError('Audio buffer');return new AudioBuffer(c,n,r);}
  async decodeAudioData(bytes,success,failure){try{const v=new DataView(bytes);if(v.byteLength<44||v.getUint32(0,false)!==0x52494646||v.getUint32(8,false)!==0x57415645)unsupported('decodeAudioData currently accepts PCM WAV');let format,channels,rate,bits,start,length;for(let p=12;p+8<=v.byteLength;){const tag=v.getUint32(p,false),n=v.getUint32(p+4,true);if(n>v.byteLength-p-8)throw new Error('Truncated WAV');if(tag===0x666d7420&&n>=16){format=v.getUint16(p+8,true);channels=v.getUint16(p+10,true);rate=v.getUint32(p+12,true);bits=v.getUint16(p+22,true);}if(tag===0x64617461){start=p+8;length=n;}p+=8+n+(n&1);}if(!start||![1,3].includes(format)||![8,16,32].includes(bits))unsupported('WAV encoding');const frames=Math.floor(length/(channels*bits/8)),out=this.createBuffer(channels,frames,rate);for(let c=0;c<channels;c++)for(let i=0;i<frames;i++){const p=start+(i*channels+c)*bits/8;out.channels[c][i]=format===3?v.getFloat32(p,true):bits===16?v.getInt16(p,true)/32768:bits===8?(v.getUint8(p)-128)/128:v.getInt32(p,true)/2147483648;}if(success)success(out);return out;}catch(e){if(failure)failure(e);throw e;}}
  async resume(){this.state='running';}async suspend(){this.state='suspended';}async close(){this.state='closed';this.nodes=[];}
}
function audioTick(){
  const ctx=contexts.find(c=>c.state==='running');if(!ctx)return;
  const current=ctx.currentTime;
  ctx.nodes=ctx.nodes.filter(n=>n.stopTime>current&&(!n.buffer||n.loop||(current-n.startTime)*n.buffer.sampleRate<n.buffer.length));
  // A disconnected/missing output must not prevent the page's visual game loop.
  if(!ctx.hasOutput||!ctx.nodes.length)return;
  const room=Math.min(1024,call('audio-room'));if(room<=0)return;
  const pcm=new Int16Array(room*2),base=Math.max(ctx.rendered,current);
  for(let i=0;i<room;i++){
    const t=base+i/ctx.sampleRate;let sample=0;
    for(const n of ctx.nodes){
      if(t<n.startTime||t>=n.stopTime)continue;let v=0;
      if(n.buffer){let p=((t-n.startTime)*n.playbackRate.at(t)+(n.offset||0))*n.buffer.sampleRate;if(n.loop)p%=n.buffer.length;if(p>=n.buffer.length)continue;for(const channel of n.buffer.channels)v+=channel[Math.floor(p)]/n.buffer.numberOfChannels;}
      else if(n.buffer===null){const phase=(t-n.startTime)*n.frequency.at(t)*Math.pow(2,n.detune.at(t)/1200),f=phase-Math.floor(phase);v=n.type==='square'?(f<.5?1:-1):n.type==='sawtooth'?2*f-1:n.type==='triangle'?1-4*Math.abs(f-.5):Math.sin(phase*Math.PI*2);}
      sample+=v*n.level(t);
    }
    pcm[i*2]=pcm[i*2+1]=Math.max(-32768,Math.min(32767,sample*32767));
  }
  call('audio-write','',[],pcm.buffer);ctx.rendered=base+room/ctx.sampleRate;
}
globalThis.AudioContext=globalThis.webkitAudioContext=AudioContext;globalThis.AudioBuffer=AudioBuffer;
globalThis.__installCrypto?.(call);
delete globalThis.__installCrypto;
globalThis.__installStorage?.(call);
delete globalThis.__installStorage;
streamBindings=globalThis.__installStreams?.({Response,TextEncoder,TextDecoder});
delete globalThis.__installStreams;
const networkBindings=globalThis.__installNetwork?.({native,call,fetch:globalThis.fetch,Event,EventTarget,TextEncoder,TextDecoder,URL,Headers,Response,dispatchTrusted:(target,event)=>nativeEventDispatch(target,event,trustedDispatchToken)});
delete globalThis.__installNetwork;
globalThis.__installFrames?.(native,nodes,call,dispatchTrusted,networkBindings?.objectURLInfo);
delete globalThis.__installFrames;
globalThis.__installWorkers?.({native,call,objectURLInfo:networkBindings?.objectURLInfo,Event,EventTarget,dispatchTrusted});
delete globalThis.__installWorkers;
delete globalThis.__workerInit;
for(const name of ['__input','__key','__fieldValue','__resize','__visibility','__loaded','__imageDone'])native.bindEventEntry?.(name,globalThis[name]);
})();
