// SPDX-FileCopyrightText: 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

package org.yuzu.yuzu_emu.views

import android.content.Context
import android.util.AttributeSet
import android.util.Rational
import android.view.SurfaceView

/**
 * FitCenter: largest view pair (V_w, V_h) that fits inside the available area
 * (S_w, S_h) while preserving the content aspect B_w/B_h, centered by the parent
 * (Gravity.CENTER). No resolution is hardcoded; 2240x1260 on a 2800x1260 panel
 * is only one runtime result.
 *
 * Integer arithmetic, multiply-then-divide, 64-bit intermediate:
 *   if S_w * B_h >= S_h * B_w:  V_h = S_h, V_w = S_h * B_w / B_h   (height fills)
 *   else:                        V_w = S_w, V_h = S_w * B_h / B_w   (width fills)
 *
 * Lemma: V_w / V_h = B_w / B_h, V_w <= S_w, V_h <= S_h, and the side that hits its
 * bound fills the available extent. Equivalence therefore does not depend on the
 * specific panel resolution.
 */
private fun fitCenter(
    availableWidth: Int,
    availableHeight: Int,
    bufferWidth: Int,
    bufferHeight: Int
): Pair<Int, Int> {
    if (bufferWidth <= 0 || bufferHeight <= 0 || availableWidth <= 0 || availableHeight <= 0) {
        return availableWidth to availableHeight
    }
    if (availableWidth.toLong() * bufferHeight >= availableHeight.toLong() * bufferWidth) {
        // Height fills the available area; derive width from the content ratio.
        val viewHeight = availableHeight
        val viewWidth = (availableHeight.toLong() * bufferWidth / bufferHeight).toInt()
        return viewWidth to viewHeight
    }
    // Width fills the available area; derive height from the content ratio.
    val viewWidth = availableWidth
    val viewHeight = (availableWidth.toLong() * bufferHeight / bufferWidth).toInt()
    return viewWidth to viewHeight
}

class FixedRatioSurfaceView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : SurfaceView(context, attrs, defStyleAttr) {
    // Content aspect as integer buffer dimensions; 0,0 is the stretch special case.
    private var bufferWidth = 0
    private var bufferHeight = 0

    /**
     * Sets the desired aspect ratio for this view
     * @param ratio the ratio to force the view to, or null to stretch to fit
     */
    fun setAspectRatio(ratio: Rational?) {
        if (ratio == null) {
            bufferWidth = 0
            bufferHeight = 0
        } else {
            bufferWidth = ratio.numerator
            bufferHeight = ratio.denominator
        }
        requestLayout()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val availableWidth = MeasureSpec.getSize(widthMeasureSpec)
        val availableHeight = MeasureSpec.getSize(heightMeasureSpec)
        if (bufferWidth != 0 && bufferHeight != 0) {
            val (viewWidth, viewHeight) = fitCenter(
                availableWidth, availableHeight, bufferWidth, bufferHeight
            )
            super.onMeasure(
                MeasureSpec.makeMeasureSpec(viewWidth, MeasureSpec.EXACTLY),
                MeasureSpec.makeMeasureSpec(viewHeight, MeasureSpec.EXACTLY)
            )
            return
        }
        super.onMeasure(widthMeasureSpec, heightMeasureSpec)
    }
}
