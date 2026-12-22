package io.github.udaykiriti.offbeat.remote.player

// What was really heard of one song, the way offbeat's Controller counts it: position polls add how far
// playback moved since the last poll; a seek moves the mark without counting. Every play heard for more
// than 0 ms is kept (offbeat has no 30 s rule; its recommender weighs plays by how much was heard).
class PlayCounter(val startedAt: Long, val durationMs: Long) {
    var heardMs = 0L; private set
    private var last = 0L

    fun poll(positionMs: Long) { heardMs += maxOf(0, positionMs - last); last = positionMs }

    fun seek(toMs: Long) { last = toMs }

    // A song that ran to its end gets the last moments since the final poll, bounded like offbeat's
    // (a file can end before the length its header claims).
    fun finish() { heardMs += (durationMs - last).coerceIn(0, 1000); last = durationMs }

    val counts get() = heardMs > 0
}
