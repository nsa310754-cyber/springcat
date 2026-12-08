package site.ragdollp.devlens

import android.graphics.Outline
import android.view.View
import android.view.ViewOutlineProvider

class RoundOutline(private val radiusPx: Float) : ViewOutlineProvider() {
    override fun getOutline(view: View, outline: Outline) {
        outline.setRoundRect(0, 0, view.width, view.height, radiusPx)
    }
}
