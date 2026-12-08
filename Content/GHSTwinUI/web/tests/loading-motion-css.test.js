const test=require('node:test');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');

// CSS contract checks complement CEF's computed-style/frame-time verification.
// Read real media blocks so moving a declaration outside its mode is detected.
function rules(source,media='all'){
 source=source.replace(/\/\*[\s\S]*?\*\//g,'');
 const result=[];let start=0;
 while(start<source.length){
  const open=source.indexOf('{',start);if(open<0)break;
  const selector=source.slice(start,open).trim();let end=open+1,depth=1;
  while(end<source.length&&depth){if(source[end]==='{')depth++;if(source[end]==='}')depth--;end++;}
  const body=source.slice(open+1,end-1);start=end;
  if(selector.startsWith('@media'))result.push(...rules(body,selector.replace(/\s/g,'')));
  else if(!selector.startsWith('@'))for(const part of selector.split(',')){
   const declarations=Object.fromEntries(body.split(';').filter(s=>s.includes(':')).map(s=>{
    const i=s.indexOf(':');return[s.slice(0,i).trim(),s.slice(i+1).trim()];
   }));
   result.push({selector:part.trim(),media,declarations});
  }
 }
 return result;
}
const read=file=>fs.readFileSync(path.join(__dirname,'..',file),'utf8');
const css=['style.css','inventory.css','inventory-location-design.css'].flatMap(file=>rules(read(file)));
const busy=[
 '.inv-overview-loading .inv-request-badge .icon',
 '.inv-overview [data-action="inventory-summary-refresh"]:disabled .icon',
 '.loc-list[data-read-state="loading"] .inv-heading .icon',
 '.loc-reading-badge .icon'
];
const mode=value=>'@media(prefers-reduced-motion:'+value+')';
function declaration(selector,media){
 return Object.assign({},...css.filter(r=>r.selector===selector&&r.media===mode(media)).map(r=>r.declarations));
}

test('normal-motion inventory read and refresh indicators retain continuous rotation',()=>{
 for(const selector of busy){
  const style=declaration(selector,'no-preference');
  assert.match(style.animation||'',/^inventory-read-spin\s+[1-9][\d.]*s\s+linear\s+infinite$/,selector);
  assert.equal(style['transform-origin'],'center',selector);
 }
});
test('reduced-motion busy feedback overrides the global zero-duration rule',()=>{
 assert.match(declaration('*','reduce')['animation-duration'],/^0ms\s*!important$/);
 for(const selector of busy){
  const style=declaration(selector,'reduce');
  assert.match(style.animation||'',/^inventory-read-spin\s+[1-9][\d.]*s\s+linear\s+infinite$/,selector);
  assert.match(style['animation-duration']||'',/^[1-9][\d.]*s\s*!important$/,selector);
  assert.equal(style['transform-origin'],'center',selector);
 }
});
test('busy-motion exception stays scoped and does not animate idle icons or skeletons',()=>{
 const exceptions=css.filter(r=>r.media===mode('reduce')&&r.declarations.animation?.includes('inventory-read-spin'));
 assert.deepEqual(exceptions.map(r=>r.selector).sort(),[...busy].sort());
 assert.equal(declaration('.loc-rack-loading .loc-placeholder','reduce').animation,undefined);
 assert.match(declaration('.loc-rack-loading .loc-placeholder','no-preference').animation,/loc-read-pulse/);
 for(const rule of css.filter(r=>['*',':root','html','body'].includes(r.selector))){
  assert.equal(rule.declarations['animation-iteration-count'],undefined);
  assert.equal(rule.declarations['animation-play-state'],undefined);
 }
});
