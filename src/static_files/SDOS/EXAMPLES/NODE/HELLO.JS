const { EventEmitter } = require('events');
const path = require('path');
class Greeter extends EventEmitter {
    greet(name) { this.emit('hello', `Hello, ${name}!`); }
}
const greeter = new Greeter();
greeter.on('hello', console.log);
greeter.greet(process.argv[2] || 'SDOS');
console.log('Script:', path.basename(__filename));
console.log('UTF-8 bytes:', Buffer.byteLength('Hello'));
setTimeout(async () => console.log('Timer and Promise:', await Promise.resolve(42)), 100);
