const fs=require('node:fs'), vm=require('node:vm'), assert=require('node:assert/strict'), path=require('node:path');
const html=fs.readFileSync(path.join(__dirname,'../firmware/main/web_setup.html'),'utf8');
const elements={};
function element(){return {value:'',textContent:'',children:[],disabled:false,appendChild(c){this.children.push(c)},replaceChildren(...c){this.children=c},focus(){},select(){}};}
for(const [,id] of html.matchAll(/id="([^"]+)"/g))elements[id]=element();
const requests=[];let failScan=false;
const sandbox={document:{getElementById:id=>elements[id],createElement:()=>element(),execCommand:()=>true},navigator:{},confirm:()=>true,fetch:async(url,options)=>{
 requests.push({url,options});return {ok:!(url==='/scan'&&failScan),text:async()=>failScan?'扫描失败':'已保存',json:async()=>url==='/scan'?{networks:[{ssid:'Office',rssi:-40,secure:true},{ssid:'<img src=x>',rssi:-65,secure:false}]}:{id:'020000000001',name:'Lz12-USB-BRG-000001'}};
}};
vm.createContext(sandbox);vm.runInContext(html.match(/<script>([\s\S]*?)<\/script>/)[1],sandbox);
(async()=>{
 await new Promise(setImmediate);
 assert.ok(elements.networks,'Wi-Fi selector missing');
 assert.equal(elements.networks.children[1].value,'Office');
 assert.ok(elements.networks.children[2].textContent.includes('<img src=x>'),'SSID must remain literal text');
 elements.networks.value='Office';elements.networks.onchange();assert.equal(elements.ssid.value,'Office');
 assert.equal(elements.deviceId.value,'020000000001');
 elements.wifiPassword.value='some-password';elements.tailscaleKey.value='tskey-auth-example';
 await elements.settings.onsubmit({preventDefault(){}});
 const save=requests.find(r=>r.url==='/configure');assert.deepEqual(JSON.parse(save.options.body),{ssid:'Office',wifiPassword:'some-password',tailscaleKey:'tskey-auth-example'});
 await elements.forgetClients.onclick();assert.ok(requests.some(r=>r.url==='/forget-clients'&&r.options.method==='POST'));
 failScan=true;await elements.scan.onclick();assert.ok(elements.scanStatus.textContent.includes('扫描失败'));assert.equal(elements.scan.disabled,false);assert.equal(elements.ssid.value,'Office');
 await elements.restart.onclick();assert.ok(requests.some(r=>r.url==='/restart'));
 for(const r of requests)assert.equal(r.options.headers['X-USB-Bridge'],'setup');
 console.log('Setup: auto scan, selection, literal SSID, identifier, revoke, save, retry and restart passed');
})().catch(e=>{console.error(e);process.exitCode=1;});
