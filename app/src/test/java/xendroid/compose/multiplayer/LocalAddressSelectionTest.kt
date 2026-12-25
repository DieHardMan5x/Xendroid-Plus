package xendroid.compose.multiplayer

import org.junit.Assert.assertEquals
import org.junit.Test
import xendroid.compose.core.SystemLink
import java.net.InetAddress

class LocalAddressSelectionTest {
    private fun ip(text: String) = InetAddress.getByName(text)

    private fun csv(vararg raw: Pair<String, String>) = SystemLink.formatLocalAddrsCsv(
        SystemLink.selectLocalAddresses(raw.map { (name, address) -> SystemLink.RawAddress(name, ip(address), 24) }),
    )

    @Test fun privateLanAndVpnAddressesAreUsable() {
        listOf(
            "wlan0" to "192.168.1.5", "swlan0" to "192.168.43.1", "eth0" to "10.0.0.2", "wlan0" to "172.31.0.1",
            "tun0" to "100.101.102.103", "tun0" to "100.64.0.1", "tun0" to "100.127.255.254",
            "tun0" to "10.8.0.2", "wg0" to "10.66.66.2", "tailscale0" to "100.90.1.1",
        ).forEach { (name, address) ->
            assertEquals("$name $address", true, SystemLink.isUsableLocalIpv4(name, ip(address)))
        }
    }

    @Test fun publicCarrierAndLocalOnlyAddressesAreNot() {
        listOf(
            "wlan0" to "172.32.0.1", "tun0" to "100.63.255.255", "tun0" to "100.128.0.1", "tun0" to "8.8.8.8",
            "rmnet_data0" to "100.72.3.4", "rmnet_data0" to "10.12.0.5", "ccmni0" to "100.72.3.4",
            "v4-rmnet_data0" to "192.0.0.4", "v4-wlan0" to "192.0.0.4", "ipsec0" to "10.0.0.9",
            "lo" to "127.0.0.1", "tun0" to "127.0.0.1", "wlan0" to "169.254.1.1", "tun0" to "169.254.1.1",
            "wlan0" to "100.72.3.4",
        ).forEach { (name, address) ->
            assertEquals("$name $address", false, SystemLink.isUsableLocalIpv4(name, ip(address)))
        }
    }

    @Test fun lanComesBeforeVpnAndVpnBeforeMobileData() {
        assertEquals(
            "192.168.1.5,100.90.1.1,fd7a:115c:a1e0:0:0:0:0:1,2001:db8:0:0:0:0:0:2",
            csv(
                "rmnet_data0" to "2001:db8::2", "tun0" to "fd7a:115c:a1e0::1",
                "tun0" to "100.90.1.1", "wlan0" to "192.168.1.5",
            ),
        )
        assertEquals("100.90.1.1", csv("rmnet_data0" to "100.72.3.4", "tun0" to "100.90.1.1"))
    }

    @Test fun selectionNamesTheKindRepairsThePrefixAndDropsRepeats() {
        val out = SystemLink.selectLocalAddresses(
            listOf(
                SystemLink.RawAddress("tailscale0", ip("100.90.1.1"), 0),
                SystemLink.RawAddress("wlan0", ip("192.168.1.5"), 24),
                SystemLink.RawAddress("wlan0", ip("192.168.1.5"), 24),
                SystemLink.RawAddress("wlan0", ip("fe80::1"), 64),
                SystemLink.RawAddress("rmnet_data0", ip("2001:db8::2"), 64),
            ),
        )
        assertEquals(listOf("Wi-Fi", "VPN", "Other"), out.map { it.kind })
        assertEquals(listOf(24, 24, 64), out.map { it.prefixLength })
    }
}
