# SPDX-License-Identifier: MIT
"""Source files for the isolated AirDrop IPv6/TCP stack."""
from pathlib import Path
import tarfile


_PLUGIN = Path(__file__).resolve().parents[1] / "plugins/android_mta"
_CORE = ("def", "inet_chksum", "init", "ip", "mem", "memp", "netif", "pbuf",
         "tcp", "tcp_in", "tcp_out", "timeouts", "ipv6/ip6", "ipv6/ip6_addr")


def extract(directory):
    with tarfile.open(_PLUGIN / "third_party/lwip-2.2.1-source.tar.gz") as archive:
        archive.extractall(directory, filter="data")
    src = Path(directory) / "lwip-2.2.1/src"
    # Router solicitation is off, leaving nd6_restart_netif's argument unused.
    # Limit the warning exception to this upstream translation unit.
    nd6 = src / "nd6_port.c"
    nd6.write_text('#pragma GCC diagnostic ignored "-Wunused-parameter"\n'
                   '#include "core/ipv6/nd6.c"\n', encoding="ascii")
    sources = tuple(src / "core" / (name + ".c") for name in _CORE)
    return (*sources, nd6), (_PLUGIN / "lwip_port", src / "include")
