const test = require('node:test');
const assert = require('node:assert/strict');
const {boot} = require('./harness');

function devicePanel(warehouseId) {
  const app = boot({productionEntry: true, reducedMotion: false, search: '?liveInventory=1&warehouseId=' + warehouseId});
  const equipment = Array.from({length: 10}, (_, i) => ({id: 'AGV-' + String(i + 1).padStart(2, '0'), type: 'agv'}));
  const facilities = [{id: 'CH-01', type: 'charger'}];
  app.window.twinReceive({equipment, facilities});
  app.window.twinNavigate('devices');
  assert.equal(app.elements.main.getAttribute('aria-busy'), 'true');
  app.advance(300);
  return {app, equipment, facilities};
}

for (const warehouse of ['108', '66']) {
  test('device interactions respond to consecutive clicks without fading the panel in warehouse ' + warehouse, () => {
    const {app} = devicePanel(warehouse);
    const expectImmediate = (action, text) => {
      app.click(action);
      assert.equal(app.elements.main.getAttribute('aria-busy'), null);
      assert.equal(app.elements.page.classList.contains('page-leave'), false);
      assert.ok(app.html().includes(text), text);
    };
    expectImmediate({action:'tab', key:'devices.facility', value:'true'}, 'CH-01');
    expectImmediate({action:'tab', key:'devices.facility', value:'false'}, 'AGV-01');
    expectImmediate({action:'page', scope:'devices', value:'2'}, 'AGV-05');
    expectImmediate({action:'tab', key:'devices.facility', value:'false'}, 'AGV-05');
    expectImmediate({action:'device', id:'AGV-05'}, 'AGV-05');
    expectImmediate({action:'tab', key:'deviceTab', value:'task'}, '作业信息');
    expectImmediate({action:'tab', key:'deviceTab', value:'events'}, '设备事件接口');
    expectImmediate({action:'back'}, 'AGV-05');
    app.window.twinNavigate('scene');
    assert.equal(app.elements.main.getAttribute('aria-busy'), 'true');
  });
}

test('the first visible device on the second page updates when its native record changes', () => {
  const {app, equipment, facilities} = devicePanel('108');
  app.click({action:'page', scope:'devices', value:'2'});
  app.advance(300);
  assert.ok(app.html().includes('AGV-05'));
  equipment[4] = {...equipment[4], id:'AGV-05B'};
  app.window.twinReceive({equipment, facilities});
  assert.ok(app.html().includes('AGV-05B'));
});
