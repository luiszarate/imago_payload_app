package aero.imago.payloadcontrol.core

/**
 * What a settings page's reads brought. A value that follows a change made here is its
 * acknowledgement, which says nothing about reads.
 */
class SettingReads {
    private val answered = mutableSetOf<String>()
    private val written = mutableSetOf<String>()

    fun start() {
        answered.clear()
        written.clear()
    }

    fun wrote(id: String) {
        written += id
    }

    fun arrived(id: String) {
        if (id !in written) answered += id
    }

    /** Those still to ask for. */
    fun missing(ids: Collection<String>): List<String> = ids.filter { it !in answered && it !in written }

    /** Not one was answered: reads do not get through (Herelink's forwarding, 2026-12-21). */
    fun silent(ids: Collection<String>): Boolean = ids.none { it in answered }
}
