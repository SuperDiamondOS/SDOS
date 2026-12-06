/* Origin selection and persistent writes are enforced by the native host. */
globalThis.__installStorage = function(call) {
  'use strict';
  const parse=JSON.parse, stringify=JSON.stringify, states=new WeakMap();
  const error=(name,message)=>Object.assign(new Error(message),{name});
  function load(kind) {
    const raw=call('storage-load','',[kind]);
    if(typeof raw!=='string')throw error('SecurityError','Storage is unavailable for this origin');
    let pairs;
    try{pairs=parse(raw);}catch(e){throw error('InvalidStateError','Invalid stored data');}
    if(!Array.isArray(pairs)||pairs.some(p=>!Array.isArray(p)||p.length!==2||typeof p[0]!=='string'||typeof p[1]!=='string'))
      throw error('InvalidStateError','Invalid stored data');
    return new Map(pairs);
  }
  function kindOf(self){if(!states.has(self))throw new TypeError('Illegal invocation');return states.get(self);}
  function save(kind,values){const rc=call('storage-save',stringify(Array.from(values)),[kind]);if(rc!==0)throw error(rc===-2?'QuotaExceededError':'SecurityError','Storage could not be saved');}
  class Storage {
    constructor(){throw new TypeError('Illegal constructor');}
    get length(){return load(kindOf(this)).size;}
    key(index){const values=Array.from(load(kindOf(this)).keys());return values[Number(index)>>>0]??null;}
    getItem(key){if(!arguments.length)throw new TypeError('A key is required');return load(kindOf(this)).get(String(key))??null;}
    setItem(key,value){if(arguments.length<2)throw new TypeError('A key and value are required');const kind=kindOf(this),values=load(kind);values.set(String(key),String(value));save(kind,values);}
    removeItem(key){if(!arguments.length)throw new TypeError('A key is required');const kind=kindOf(this),values=load(kind);if(values.delete(String(key)))save(kind,values);}
    clear(){const kind=kindOf(this);if(load(kind).size)save(kind,new Map());}
  }
  const objects=[0,1].map(kind=>{
    const target=Object.create(Storage.prototype);states.set(target,kind);
    const proxy=new Proxy(target,{
      get(t,key,receiver){if(typeof key==='symbol'||key in t)return Reflect.get(t,key,receiver);return load(kind).get(String(key));},
      set(t,key,value){if(typeof key==='symbol')return Reflect.set(t,key,value);Storage.prototype.setItem.call(proxy,key,value);return true;},
      deleteProperty(t,key){if(typeof key==='symbol')return Reflect.deleteProperty(t,key);Storage.prototype.removeItem.call(proxy,key);return true;},
      ownKeys(t){return [...Reflect.ownKeys(t),...Array.from(load(kind).keys()).filter(key=>!Object.hasOwn(t,key))];},
      getOwnPropertyDescriptor(t,key){const own=Reflect.getOwnPropertyDescriptor(t,key);if(own)return own;const values=load(kind);if(typeof key==='string'&&values.has(key))return {value:values.get(key),writable:true,enumerable:true,configurable:true};},
      has(t,key){return key in t||load(kind).has(String(key));},
      defineProperty(t,key,d){if(typeof key==='symbol')return Reflect.defineProperty(t,key,d);if('get' in d||'set' in d||d.configurable===false)return false;Storage.prototype.setItem.call(proxy,key,d.value);return true;},
      preventExtensions(){return false;}
    });states.set(proxy,kind);return proxy;
  });
  Object.defineProperty(Storage.prototype,Symbol.toStringTag,{value:'Storage',configurable:true});
  globalThis.Storage=Storage;
  ['localStorage','sessionStorage'].forEach((name,kind)=>Object.defineProperty(globalThis,name,{enumerable:true,configurable:true,get(){load(kind);return objects[kind];}}));
};
