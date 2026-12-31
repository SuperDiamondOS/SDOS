// Runs in SDOS: NODE DATA.JS write|check|change|busy FOLDER
// Files whose content is known from their number: repeating bytes (good for compression), random bytes, all sizes
// around the block limits.
const fs = require('fs');
const [mode, folder] = process.argv.slice(2);
const sizes = [0, 1, 511, 512, 513, 4095, 4096, 4097, 8192, 20000, 65536, 65537, 200000, 700000];
function content(number, size) {
    const bytes = Buffer.from(new Uint8Array(size));
    let x = number * 7919 + 1;
    for (let i = 0; i < size; i++) {
        if (((i >> 9) & 1) === (number & 1)) bytes[i] = number + (i >> 12);
        else { x = (x * 1103515245 + 12345) % 2147483648; bytes[i] = x >> 16; }
    }
    return bytes;
}
function same(a, b) {
    if (a.length !== b.length) return false;
    for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
    return true;
}
const name = number => folder + '/file-' + number + '.bin';
if (mode === 'write' || mode === 'change') {
    if (!fs.existsSync(folder)) fs.mkdirSync(folder, { recursive: true });
    const add = mode === 'change' ? 50 : 0;
    sizes.forEach((size, i) => fs.writeFileSync(name(i), content(i + add, add ? sizes[sizes.length - 1 - i] : size)));
    console.log('DATA WRITTEN');
} else if (mode === 'check' || mode === 'check-changed') {
    const add = mode === 'check-changed' ? 50 : 0;
    let wrong = 0;
    sizes.forEach((size, i) => {
        const expected = content(i + add, add ? sizes[sizes.length - 1 - i] : size);
        if (!same(fs.readFileSync(name(i)), expected)) { wrong++; console.log('WRONG CONTENT ' + name(i)); }
    });
    console.log(wrong ? 'DATA DAMAGED' : 'DATA GOOD');
} else if (mode === 'busy') {
    // Writes until the power is cut.
    if (!fs.existsSync(folder)) fs.mkdirSync(folder, { recursive: true });
    console.log('BUSY WRITING');
    for (let i = 0; ; i++) fs.writeFileSync(folder + '/busy-' + (i % 5) + '.bin', content(i % 90, 30000));
} else console.log('Usage: NODE DATA.JS write|check|change|check-changed|busy FOLDER');
