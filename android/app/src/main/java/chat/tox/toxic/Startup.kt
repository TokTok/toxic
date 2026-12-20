// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026 The TokTok team.

package chat.tox.toxic

import android.content.Context

/** Command-line options read once when toxic starts. */
data class Startup(
    /** Off by default: TCP relays only, like toxic --force-tcp. */
    val udp: Boolean = false,
    val lanDiscovery: Boolean = true,
    val proxy: String = NO_PROXY,
    val proxyHost: String = "",
    val proxyPort: Int = 0,
) {
    val proxied get() = proxy != NO_PROXY

    /** Whether the proxy is off or has a valid IP address and port. */
    val validProxy get() = !proxied || validHost(proxyHost) && validPort(proxyPort)

    fun save(context: Context) {
        preferences(context).edit()
            .putBoolean("udp", udp)
            .putBoolean("lan_discovery", lanDiscovery)
            .putString("proxy", proxy)
            .putString("proxy_host", proxyHost)
            .putInt("proxy_port", proxyPort)
            .commit()
    }

    /** Disable UDP when a proxy is set because UDP bypasses proxies. */
    fun args() = buildList {
        if (!udp || proxied) add("--force-tcp")
        if (!lanDiscovery) add("--no-lan")

        if (proxied) {
            add(if (proxy == SOCKS5) "--SOCKS5-proxy" else "--HTTP-proxy")
            add(proxyHost)
            add(proxyPort.toString())
        }
    }.toTypedArray()

    companion object {
        const val NO_PROXY = "none"
        const val SOCKS5 = "socks5"
        const val HTTP = "http"

        private fun preferences(context: Context) = context.getSharedPreferences("startup", Context.MODE_PRIVATE)

        fun load(context: Context): Startup {
            val saved = preferences(context)
            val default = Startup()
            return Startup(
                udp = saved.getBoolean("udp", default.udp),
                lanDiscovery = saved.getBoolean("lan_discovery", default.lanDiscovery),
                proxy = saved.getString("proxy", null) ?: default.proxy,
                proxyHost = saved.getString("proxy_host", null) ?: default.proxyHost,
                proxyPort = saved.getInt("proxy_port", default.proxyPort),
            )
        }

        /**
         * Check whether host is a literal IPv4 or IPv6 address. toxic turns DNS
         * off when using a proxy, so toxcore rejects hostnames.
         */
        fun validHost(host: String) = host.isNotEmpty() && Terminal.isIpAddress(host)

        fun validPort(port: Int) = port in 1..65535
    }
}
