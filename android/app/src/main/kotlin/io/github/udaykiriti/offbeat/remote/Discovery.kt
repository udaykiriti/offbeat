package io.github.udaykiriti.offbeat.remote

// Finding offbeat on the Wi-Fi (docs/protocol.md "Finding offbeat"): the parts without Android types, for JVM tests.

const val SERVICE_TYPE = "_offbeat._tcp"

/**
 * One `_offbeat._tcp` service. Until [resolved] only [name] is known. [address] is "ip:port" as baseUrlFor
 * takes it, or null when the service resolved to no home network address, so it cannot be used.
 */
data class Found(
    val name: String, val resolved: Boolean = false, val address: String? = null,
    val version: String = "", val phone: Boolean = false, val party: Boolean = false,
)

/** The TXT record as text; a key without "=" has a null value and becomes "". */
fun txtText(attrs: Map<String, ByteArray?>): Map<String, String> =
    attrs.mapValues { (_, v) -> v?.toString(Charsets.UTF_8) ?: "" }

/**
 * A resolved service, or null when its TXT does not say offbeat API 1. Of [hosts] the first private IPv4
 * address is kept: the token must never leave the home network, whatever the Wi-Fi announces.
 */
fun foundFrom(name: String, hosts: List<String>, port: Int, txt: Map<String, String>): Found? {
    if (txt["app"] != "offbeat" || txt["api"] != "1") return null
    val address = hosts.map { "$it:$port" }.firstOrNull { baseUrlFor(it) != null }
    return Found(name, true, address, txt["version"].orEmpty(), txt["phone"] == "1", txt["party"] == "1")
}

/** Adds [f], or replaces the entry of the same name (seen again, or resolved now); sorted by name. */
fun List<Found>.with(f: Found): List<Found> = (filter { it.name != f.name } + f).sortedBy { it.name.lowercase() }
