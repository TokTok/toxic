// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026 The TokTok team.

package chat.tox.toxic

import android.text.Editable
import android.text.Selection
import android.text.Spanned
import android.text.TextWatcher

/**
 * Buffer soft-keyboard input since the last reset. Android edits this buffer like a text field to
 * support suggestions, corrections, and swiping. We forward all edits to toxic.
 *
 * @param send callback receiving text updates for toxic.
 */
class KeyboardLine(send: (String) -> Unit) {
    val text: Editable = Editable.Factory.getInstance().newEditable("")

    /** Current input line mirrored in toxic. */
    private var typed = ""

    init {
        Selection.setSelection(text, 0)
        text.setSpan(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence, start: Int, count: Int, after: Int) {}

            override fun onTextChanged(s: CharSequence, start: Int, before: Int, count: Int) {}

            override fun afterTextChanged(s: Editable) {
                val change = sync()

                if (change.isNotEmpty()) {
                    send(change)
                }
            }
        }, 0, 0, Spanned.SPAN_INCLUSIVE_INCLUSIVE)
    }

    fun isEmpty() = text.isEmpty()

    /** Clear the buffered line. Call this if something other than the keyboard changed it in toxic. */
    fun reset() {
        typed = ""
        text.clear()
        Selection.setSelection(text, 0)
    }

    /**
     * Compute the keystrokes needed to align the toxic input line with text. We emit backspaces
     * from the first mismatch followed by the new suffix. This assumes the cursor is at the end
     * of the line.
     */
    private fun sync(): String {
        val now = text.toString()
        // commonPrefixWith doesn't split a surrogate pair.
        val same = now.commonPrefixWith(typed).length
        val out = BACKSPACE.repeat(typed.codePointCount(same, typed.length)) + now.substring(same)
        typed = now
        return out
    }

    private companion object {
        const val BACKSPACE = "\u007f"
    }
}
