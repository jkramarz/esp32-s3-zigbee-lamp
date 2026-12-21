# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage the project's WPAN, MAC and Zigbee bench into the pinned zsdr checkout."""
import argparse
from pathlib import Path
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
MAC = HERE.parent / "mac"
ZIGBEE = HERE.parent / "zigbee"
PIN = "cf3879e4bd3257ceaf2350a79133ed9a63729817"

def original(repo, name):
    return subprocess.check_output(["git", "-C", str(repo), "show", f"HEAD:{name}"]).decode()

def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Expected exactly one upstream anchor: {old!r}")
    return text.replace(old, new)

def update(repo, name, old, new, previous=()):
    path = repo / name
    current = path.read_text(encoding="utf-8")
    if current not in (old, new, *previous):
        raise SystemExit(f"Unrecognized local edit in {path}")
    path.write_text(new, encoding="utf-8", newline="\n")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zsdr", type=Path, help="Local checkout used by the Zephyr bench build")
    repo = parser.parse_args().zsdr.resolve()
    commit = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip()
    if commit != PIN:
        raise SystemExit(f"Expected zsdr {PIN}, got {commit}")

    dsp = "lib/ieee802154/ieee154_dsp.h"
    old = original(repo, dsp)
    new = replace(old, "static inline size_t ieee154_dsp_mix_decimate(uint32_t *words, size_t count_words, int16_t *out,\n"
                  "\t\t\t\t\t      int32_t qsign)",
                  "static inline size_t ieee154_dsp_mix_decimate_side(uint32_t *words, size_t count_words,\n"
                  "\t\t\t\t\t           int16_t *out, int32_t qsign, bool lo_above)")
    new = replace(new, "const int16_t *mixed = ieee154_dsp_premix(words, count_words);",
                  """int16_t *mixed = ieee154_dsp_premix(words, count_words);

	if (lo_above) {
		for (size_t n = 1; n < count_words; n += 2U) {
			mixed[2U * n] = -mixed[2U * n];
			mixed[2U * n + 1U] = -mixed[2U * n + 1U];
		}
	}""")
    new = replace(new, "/* ----------------------------------------------------------- measurement */", """static inline size_t ieee154_dsp_mix_decimate(uint32_t *words, size_t count_words, int16_t *out,
                                              int32_t qsign)
{
    return ieee154_dsp_mix_decimate_side(words, count_words, out, qsign, false);
}

/* ----------------------------------------------------------- measurement */""")
    update(repo, dsp, old, new)

    driver = "lib/ieee802154/ieee154_zsdr.c"
    old = original(repo, driver)
    new = replace(old, "static int sdr154_cca(const struct device *dev)\n{\n\tARG_UNUSED(dev);\n\treturn 0;\n}",
                  '#include "stick_s2_cca.inc"')
    new = replace(new, "mode != IEEE802154_TX_MODE_DIRECT && mode != IEEE802154_TX_MODE_CSMA_CA",
                  "mode != IEEE802154_TX_MODE_DIRECT")
    update(repo, driver, old, new)
    shutil.copyfile(HERE / "s2_cca.inc", repo / "lib/ieee802154/stick_s2_cca.inc")

    bench = "tests/bench/wpan"
    main_c = f"{bench}/src/main.c"
    old = original(repo, main_c)
    new = replace(old, '#include "wpan.h"', '#include "wpan.h"\n#include "s2_adapter.h"')
    new = replace(new, "#if defined(CONFIG_WPAN_SNIFFER)\n\tsniffer_frame(buf, len",
                  "\ts2_receive(buf, len, pan_id, short_addr);\n#if defined(CONFIG_WPAN_SNIFFER)\n\tsniffer_frame(buf, len")
    previous_main = new
    new = replace(new, '#include "s2_adapter.h"', '#include "s2_adapter.h"\n#include "zb_bench.h"')
    new = replace(new, '\tprintk("wpan: %s on channel', '\tzb_bench_boot();\n\tprintk("wpan: %s on channel')
    with_session_main = new
    new = replace(new, '\tzb_bench_boot();',
                  '\tif (IS_ENABLED(STICKS3_HOME_LAMP)) {\n\t\tatomic_clear(&rx_verbose);\n\t}\n\tzb_bench_boot();')
    update(repo, main_c, old, new, previous=(previous_main, with_session_main))

    cmake = f"{bench}/CMakeLists.txt"
    old = original(repo, cmake)
    new = old + """
target_sources(app PRIVATE src/s2/s2_adapter.c src/s2/mac_rx.c src/s2/mac_tx.c
                           src/s2/mac_dedup.c src/s2/mac_csma.c)
target_include_directories(app PRIVATE src/s2)
"""
    previous = new
    new += """
target_sources(app PRIVATE src/s2/zb_bench.c src/s2/association.c src/s2/onoff.c
                           ../../../lib/zigbee/zb_frame.c ../../../lib/zigbee/zb_crypto.c)
"""
    with_display = new + "\ntarget_sources(app PRIVATE src/s2/lamp_display.c)\n"
    with_discovery = with_display + "\ntarget_sources(app PRIVATE src/s2/zdo_lamp.c)\n"
    with_session = with_discovery + "target_include_directories(app PRIVATE src)\n"
    with_home = with_session + """
target_sources(app PRIVATE ../../../lib/zigbee/zb_mac_frame.c src/s2/zcl_basic.c)
if(STICKS3_HOME_LAMP)
  target_compile_definitions(app PRIVATE STICKS3_HOME_LAMP=1)
endif()
"""
    home_sysbuild = with_home.replace("if(STICKS3_HOME_LAMP)\n",
                                      "zephyr_get(STICKS3_HOME_LAMP SYSBUILD LOCAL)\nif(STICKS3_HOME_LAMP)\n")
    previous_home = home_sysbuild
    home_sysbuild = replace(home_sysbuild, "src/s2/onoff.c\n",
                            "src/s2/onoff.c\n                           src/s2/parent_watch.c\n")
    update(repo, cmake, old, home_sysbuild, previous=(previous, new, with_display, with_discovery,
                                                    with_session, with_home, previous_home))
    overlay = f"{bench}/socs/esp32s3_procpu.overlay"
    old = original(repo, overlay)
    panel_overlay = (HERE / "sticks3_display.overlay").read_text(encoding="utf-8")
    previous_overlay = panel_overlay.replace(
        '&spi3 {\n    status = "okay";\n    #address-cells = <1>;\n    #size-cells = <0>;',
        '&spi3 {\n    status = "okay";',
    )
    update(repo, overlay, old, old + '\n#include "sticks3_display.overlay"\n',
           previous=(old + "\n" + previous_overlay,))
    shutil.copyfile(HERE / "sticks3_display.overlay", repo / bench / "socs/sticks3_display.overlay")
    config = f"{bench}/socs/esp32s3_procpu.conf"
    old = original(repo, config)
    with_display = old + "\nCONFIG_SPI=y\nCONFIG_I2C=y\nCONFIG_DISPLAY=y\n"
    update(repo, config, old, with_display +
           "CONFIG_FLASH=y\nCONFIG_FLASH_MAP=y\nCONFIG_NVS=y\nCONFIG_NVS_DATA_CRC=y\n",
           previous=(with_display,))
    dest = repo / bench / "src/s2"
    dest.mkdir(exist_ok=True)
    for name in ("mac_rx", "mac_tx", "mac_csma", "mac_dedup"):
        for suffix in (".c", ".h"):
            shutil.copyfile(MAC / (name + suffix), dest / (name + suffix))
    for suffix in (".c", ".h"):
        shutil.copyfile(HERE / ("s2_adapter" + suffix), dest / ("s2_adapter" + suffix))
        shutil.copyfile(HERE / ("zb_bench" + suffix), dest / ("zb_bench" + suffix))
        shutil.copyfile(HERE / ("lamp_display" + suffix), dest / ("lamp_display" + suffix))
        for name in ("association", "onoff", "parent_watch", "zdo_lamp", "zcl_basic"):
            shutil.copyfile(ZIGBEE / (name + suffix), dest / (name + suffix))
    print(f"Staged the StickS3 bench firmware into {repo}")

if __name__ == "__main__":
    main()
