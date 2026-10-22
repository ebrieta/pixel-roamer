import fs from 'node:fs';
import vm from 'node:vm';
import assert from 'node:assert/strict';
const source=fs.readFileSync(new URL('../simulator/player.js',import.meta.url),'utf8');
const helper=source.slice(source.indexOf('  const clockFormats='),source.indexOf('  function cancelDwell'));
function minute(zone,iso,hasGeo=true){
 const context={Intl,Date:class extends Date {constructor(){super(iso)}}};
 vm.createContext(context);return vm.runInContext(helper+`\nlocalMinute(${JSON.stringify({timezone:zone,hasGeo})})`,context);
}
assert.equal(minute('America/New_York','2026-01-01T12:00:00Z'),420);
assert.equal(minute('America/New_York','2026-07-01T12:00:00Z'),480);
assert.equal(minute('Asia/Kolkata','2026-01-01T12:00:00Z'),1050);
assert.equal(minute('Asia/Kathmandu','2026-01-01T20:00:00Z'),105);
assert.equal(minute('Asia/Tokyo','2026-01-01T15:00:00Z'),0);
assert.equal(minute('Bad/Zone','2026-01-01T12:00:00Z'),-1);
assert.equal(minute('Asia/Tokyo','2026-01-01T12:00:00Z',false),-1);
console.log('PASS local time: summer/winter DST, fractional offset, midnight, unknown timezone/coordinates');
