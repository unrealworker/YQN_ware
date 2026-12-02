"""Run CAD1120 sorter acceptance in an owned 1920x1080 offscreen game."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).parent))
import verify_mpr_optimized_sorter_20261112 as optimized

continuous = optimized.continuous
central = optimized.central
v = optimized.v


def continuous_without_images():
    yield from v.wait('discover', v.discover, 40)
    yield from v.wait('viewport', lambda: list(v.pc.get_viewport_size()) == [1920, 1080], 10)
    for command in ('DisableAllScreenMessages', 't.MaxFPS 0', 'r.VSync 0',
                    't.IdleWhenNotForeground 0', 'Slate.bAllowThrottling 0',
                    'csv.CompressionMode 0', 'r.GPUCsvStatsEnabled 1'):
        v.console(command)
    v.sim.set_automatic_advance_for_diagnostics(False)
    initial = optimized.verify_state(v.state())
    continuous.cad_native_readback(initial)
    count = sum(len(bank['carriers']) for bank in initial['distribution_banks'])
    for name in ('CentralMovingColumns', 'CentralLiftTrays', 'CentralParcels'):
        assert v.components[name].get_instance_count() == count
    v.report['initial_instance_pool'] = {n: c.get_instance_count() for n, c in v.components.items()}
    yield from continuous.empty_and_pause()
    yield from continuous.active_and_cadence()
    yield from continuous.blocked_outputs()
    yield from continuous.performance()
    assert v.report['initial_instance_pool'] == {n: c.get_instance_count() for n, c in v.components.items()}
    v.record('conserved_ids_and_bounded_native_instance_pools')


def check_exchange_pose(name, value):
    checked = central.readback(central.verify_state(value))
    assert v.same_pose(v.fixed_camera, v.camera())
    v.record(name, native_readback=checked, **central.summary(value))
    yield


def save_stage_summary(name, value):
    # Exchange checks keep a reference to each saved stage in the main report.
    path = v.OUT / (name + '.json')
    path.write_text(v.encode_report(central.summary(value)), encoding='utf8')
    return str(path)


def run():
    v.report.update(scope='CAD1120 continuous sorting and whole-cart exchange',
                    limitations=['Simulation timing uses configured demonstration values.'])
    yield from optimized.run()
    assert not v.report['captures'] and not v.report['sequence'] and not v.report['infeed_sequence']
    v.report.update(scope='CAD1120 continuous sorting, both cart profiles and seven retained CAD workers.')


if __name__ == '__main__':
    continuous.run = continuous_without_images
    central.capture = check_exchange_pose
    central.save_stage = save_stage_summary
    v.BASE = v.ROOT / 'Saved/MPR/cad_revision_1120/runtime_sorter'
    v.run = run
    v.main()
