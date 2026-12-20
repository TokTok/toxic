// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026 The TokTok team.

package chat.tox.toxic

import android.view.Surface
import java.util.concurrent.Executors

/** This object runs toxic on a dedicated thread behind a terminal (session.c). */
object Terminal {
    init {
        System.loadLibrary("toxic")
    }

    private val writer = Executors.newSingleThreadExecutor { runnable ->
        Thread(runnable, "terminal-write").apply { isDaemon = true }
    }

    /** Placeholder in the cell after a double-width character (VTERM_WIDE_TAIL). */
    const val WIDE_TAIL = -1

    /**
     * Maximum code points per cell: base character plus 4 combining marks
     * (VTERM_CELL_CHARS).
     */
    const val CELL_CHARS = 5

    /** Cell look layout: ARGB foreground and background plus style flags (Vterm_Look). */
    const val LOOK_INTS = 3

    // Style flags from vterm.h (VTERM_BOLD, VTERM_ITALIC, and VTERM_UNDERLINE).
    const val BOLD = 1 shl 18
    const val ITALIC = 1 shl 20
    const val UNDERLINE = 1 shl 21

    fun interface Listener {
        /** This runs on the terminal thread. */
        fun onScreenChanged()
    }

    interface CallListener {
        /** Called when a video window (Calls.PREVIEW or Calls.RECEIVE) opens or closes. Runs on toxic threads. */
        fun onVideoWindow(window: Int, shown: Boolean, width: Int, height: Int)

        /** Called when toxic starts or stops using the microphone. Runs on toxic threads. */
        fun onCallAudio(on: Boolean)
    }

    @Volatile
    var listener: Listener? = null

    @Volatile
    var callListener: CallListener? = null

    // Called from session.c. These must return void, or JNI won't find them.

    @JvmStatic
    @Suppress("unused")
    private fun onVideoWindow(window: Int, shown: Boolean, width: Int, height: Int) {
        callListener?.onVideoWindow(window, shown, width, height)
    }

    @JvmStatic
    @Suppress("unused")
    private fun onCallAudio(on: Boolean) {
        callListener?.onCallAudio(on)
    }

    @JvmStatic
    @Suppress("unused")
    private fun onScreenChanged() {
        listener?.onScreenChanged()
    }

    /**
     * Start toxic once per process using home for data files and args as CLI flags. Subsequent
     * calls are ignored.
     */
    @JvmStatic
    external fun start(home: String, cache: String, args: Array<String>, rows: Int, cols: Int): Boolean

    /** Check if OpenSSL can parse a DER certificate. */
    @JvmStatic
    external fun readsCertificate(der: ByteArray): Boolean

    /** Check if address is a literal IPv4 or IPv6 address accepted by inet_pton. */
    @JvmStatic
    external fun isIpAddress(address: String): Boolean

    /** Check if toxic is waiting at its no-echo password prompt. */
    @JvmStatic
    external fun isPasswordPrompt(): Boolean

    /** Type data into toxic on a background thread so a full pty cannot block the UI. */
    fun write(data: ByteArray) {
        val copy = data.copyOf()
        writer.execute { writeNative(copy) }
    }

    @JvmStatic
    private external fun writeNative(data: ByteArray)

    /** Tell toxic to save data and exit the process. */
    @JvmStatic
    external fun quit()

    @JvmStatic
    external fun resize(rows: Int, cols: Int)

    /** Set the drawing surface for a video window or pass null to detach. */
    @JvmStatic
    external fun setVideoSurface(window: Int, surface: Surface?)

    /**
     * Copy the screen row by row into chars (CELL_CHARS per cell, 0 after the last) and looks
     * (LOOK_INTS per cell).
     */
    @JvmStatic
    external fun snapshot(rows: Int, cols: Int, chars: IntArray, looks: IntArray)
}
