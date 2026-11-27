"""Kconfig's bounds for the times command mode computes with (command-mode.md 2.2, F-399).

pb's timeouts count microseconds in 32 bits (pb/delay.h), so a time in seconds
that Kconfig lets through must fit there. Kconfig is where a build's values are
decided, so these tests read Kconfig as the build does; no device runs.

Also the option of the core's serial download stop (board.md 5.1, F-251), and
that speculative mode and the installed source exclude each other (D-100).
"""

from __future__ import annotations

import importlib
from typing import TYPE_CHECKING, Any

import pytest

from .pbtest import REPO_ROOT

if TYPE_CHECKING:
    from collections.abc import Callable

READY_TIMEOUT = "CM_TRANSPORT_READY_TIMEOUT"
SERIAL_DOWNLOAD_STOP = "CM_ON_SERIAL_DOWNLOAD"
# pb_timeout_init_us() refuses 0 and UINT32_MAX: a refused timeout has expired
TIMEOUT_US_MAX = 2**32 - 2
DEFCONFIGS = sorted(p.name for p in (REPO_ROOT / "configs").glob("*_defconfig"))


@pytest.fixture
def load_config(monkeypatch: pytest.MonkeyPatch) -> Callable[[str], Any]:
    """Return a function that reads Kconfig with a defconfig of configs/."""
    # Kconfig's 'source' lines are relative to the source tree
    monkeypatch.chdir(REPO_ROOT)
    monkeypatch.syspath_prepend(str(REPO_ROOT / "scripts"))
    kconfiglib = importlib.import_module("kconfiglib")

    def load(defconfig: str) -> Any:  # noqa: ANN401
        kconf = kconfiglib.Kconfig("src/Kconfig", warn=False)
        kconf.load_config(str(REPO_ROOT / "configs" / defconfig))
        return kconf

    return load


@pytest.mark.parametrize("seconds", [0, 4295, 100000, 2**31 - 1])
def test_ready_timeout_outside_its_range_is_not_used(
    load_config: Callable[[str], Any], seconds: int
) -> None:
    # 0 is a timeout that has expired when it is started: command mode would
    # leave at its first poll. Above 4294 s the microseconds wrap in 32 bits,
    # and above 2147 s they overflowed a 32-bit long.
    sym = load_config("host_defconfig").syms[READY_TIMEOUT]
    sym.set_value(str(seconds))

    assert 1 <= int(sym.str_value) * 1000000 <= TIMEOUT_US_MAX


@pytest.mark.parametrize("seconds", [1, 10, 2147, 2148, 4294])
def test_ready_timeout_inside_its_range_is_kept(
    load_config: Callable[[str], Any], seconds: int
) -> None:
    sym = load_config("host_defconfig").syms[READY_TIMEOUT]
    sym.set_value(str(seconds))

    assert int(sym.str_value) == seconds


@pytest.mark.parametrize("defconfig", DEFCONFIGS)
def test_ready_timeout_of_every_defconfig_fits(
    load_config: Callable[[str], Any], defconfig: str
) -> None:
    kconf = load_config(defconfig)

    if kconf.syms["CM"].str_value != "y":
        pytest.skip("No command mode in this build")

    assert 1 <= int(kconf.syms[READY_TIMEOUT].str_value) * 1000000 <= TIMEOUT_US_MAX


@pytest.mark.parametrize("defconfig", DEFCONFIGS)
def test_eol_is_off_unless_the_product_chose_it(
    load_config: Callable[[str], Any], defconfig: str
) -> None:
    # EOL is the product's option, off by default (system.md 4, F-263): no
    # board's build can enter EOL. The host's have it, for the tests
    eol = load_config(defconfig).syms["SLC_EOL"]
    hosts = ("host_defconfig", "host_speculative_defconfig")

    assert eol.str_value == ("y" if defconfig in hosts else "n")


def test_eol_is_off_by_default(load_config: Callable[[str], Any]) -> None:
    eol = load_config("host_defconfig").syms["SLC_EOL"]
    eol.unset_value()

    assert eol.str_value == "n"


@pytest.mark.parametrize("defconfig", DEFCONFIGS)
def test_serial_download_stop_is_on_where_there_is_command_mode(
    load_config: Callable[[str], Any], defconfig: str
) -> None:
    # board.md 5.1 (F-251): the core's serial download stop is on by default,
    # in every build that has a command mode to stop in, and no board in the
    # tree turns it off
    kconf = load_config(defconfig)

    assert kconf.syms[SERIAL_DOWNLOAD_STOP].str_value == kconf.syms["CM"].str_value


def test_serial_download_stop_is_an_option(load_config: Callable[[str], Any]) -> None:
    # A product that boots from storage after a serial download turns it off
    kconf = load_config("host_defconfig")
    sym = kconf.syms[SERIAL_DOWNLOAD_STOP]

    assert sym.str_value == "y"
    sym.set_value("n")
    assert sym.str_value == "n"

    # Without command mode there is nothing to turn on
    sym.set_value("y")
    kconf.syms["CM"].set_value("n")
    assert sym.str_value == "n"


def test_the_host_s_second_configuration_differs_in_its_watchdog_and_mode_only(
    load_config: Callable[[str], Any],
) -> None:
    # pb-host-speculative (F-341) is pb-host with the watchdog fake and A/B's
    # speculative mode. It links the default's libraries, and its tests stand
    # for the default's board: a symbol that drifted apart would be a board
    # of its own. Without the installed source, which speculative mode
    # excludes (boot.md 3.6, item 8)
    default = load_config("host_defconfig")
    speculative = load_config("host_speculative_defconfig")
    differ = {
        name
        for name, sym in default.syms.items()
        if sym.str_value != speculative.syms[name].str_value
    }

    assert differ == {
        "ENABLE_WATCHDOG",
        "WATCHDOG_TIMEOUT",
        "BOOT_AB_SPECULATIVE",
        "BOOT_INSTALL",
        "BOOT_INSTALL_CHUNK_kB",
    }


def test_speculative_mode_excludes_the_installed_source(
    load_config: Callable[[str], Any],
) -> None:
    # Its alternation would install on every boot (boot.md 3.6, item 8,
    # D-100): a build has one or the other, and a board's 'install' member
    # is there only with BOOT_INSTALL
    kconf = load_config("host_defconfig")
    install = kconf.syms["BOOT_INSTALL"]
    assert install.str_value == "y"

    kconf.syms["ENABLE_WATCHDOG"].set_value("y")
    kconf.syms["BOOT_AB_SPECULATIVE"].set_value("y")

    assert install.str_value == "n"
    install.set_value("y")
    assert install.str_value == "n"
