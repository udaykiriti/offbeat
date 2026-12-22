package io.github.udaykiriti.offbeat.remote.player

// What the player shows from Wi-Fi sync, without Android types so JVM tests reach it.

/**
 * Playlists: the ones Wi-Fi sync saved ([synced]: name -> offbeat ids, mapped to songs by [song]) and the .m3u8
 * [files] read through MediaStore. Same name, case aside: the synced one wins.
 */
fun <S> mergeLists(synced: Map<String, List<Long>>, song: (Long) -> S?, files: List<Pair<String, List<S>>>): List<Pair<String, List<S>>> {
    val names = synced.keys.map { it.lowercase() }.toSet()
    return synced.map { (name, ids) -> name to ids.mapNotNull(song) } + files.filter { it.first.lowercase() !in names }
}

/**
 * Hearts to set from offbeat's [liked] ids, asked for at [asked], for the synced songs in [rows] (offbeat id -> phone key).
 * Newest change wins: a heart the phone changed at or after [asked] ([changedAt], 0 for never) is newer than the answer
 * and stays; older phone changes were already sent up through /api/history, so offbeat's answer holds them.
 */
fun <K> mergeLikes(liked: Set<Long>, rows: Map<Long, K>, changedAt: (K) -> Long, asked: Long): Map<K, Boolean> =
    rows.filterValues { changedAt(it) < asked }.entries.associate { (id, k) -> k to (id in liked) }
