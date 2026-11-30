package aero.imago.payloadcontrol.quest

import android.content.Context
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Shader
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.PorterDuff
import android.graphics.RectF
import android.graphics.Typeface
import android.os.SystemClock
import android.view.Surface
import java.util.Locale

/**
 * The operator interface around and over the virtual screen, laid out like the other apps:
 * a top bar (connection, status), the camera rail on the left, the gimbal rail on the right,
 * a bottom bar (head tracking, tracker, thermal controls, notices), and over the picture the
 * tracking box, the AI detections, the pointer and the video badge.
 *
 * Painted with a Canvas onto a Surface the native side samples as a texture; transparent
 * over the picture. It is an immediate-mode interface: every frame the buttons are laid
 * out, hit-tested against the right controller's pointer and drawn. A press of the right
 * trigger arrives as a click counted by the native side; held buttons (zoom) follow the
 * trigger's level. Clicks on the picture itself start tracking there, as a tap does on the
 * tablets. Commands go back through NativeBridge.command and run on the XR thread.
 */
internal class HudPainter(
    context: Context,
    private val surface: Surface?,
    private val profileNames: List<String>,
    private val backend: Backend = NativeBackend,
    /** False in tests: hover, press and fades jump to their end state. */
    private val animated: Boolean = true,
    /** A map tile if it is in memory (TileStore.bitmap); null hides the map altogether. */
    private val tiles: ((String, TileId) -> android.graphics.Bitmap?)? = null,
    mapSettings: MapSettings = MapSettings(),
    /** The map was shown, hidden, zoomed or its style changed: to keep. */
    private val onMap: (MapSettings) -> Unit = {},
    /** A Controls slider was let go: profile index and the stick settings to keep. */
    private val onControls: (Int, StickSettings) -> Unit = { _, _ -> },
    private val onExit: () -> Unit,
) {
    /** The right stick's feel, as the Controls sheet leaves it. */
    data class StickSettings(val maxSpeedDps: Float, val zoomCompensation: Float, val expo: Float, val fineAimDps: Float,
                             val controllerLabels: Boolean = true)

    /** Where the snapshot comes from and the commands go: the native app, or a test. */
    interface Backend {
        fun snapshot(out: FloatArray): Boolean
        fun command(command: Int, a: Float, b: Float)
        fun paletteName(cameraType: Int, index: Int): String
        /** The picture sizes of a camera's stream levels (1 EO, 2 IR): width, height, width... */
        fun streamResolutions(camera: Int): IntArray
        /** A sheet covers the picture: the native side brings its layer forward. */
        fun sheetOpen(open: Boolean)
    }

    object NativeBackend : Backend {
        override fun snapshot(out: FloatArray) = NativeBridge.hudSnapshot(out)
        override fun command(command: Int, a: Float, b: Float) = NativeBridge.command(command, a, b)
        override fun paletteName(cameraType: Int, index: Int) = NativeBridge.irPaletteName(cameraType, index)
        override fun streamResolutions(camera: Int): IntArray = NativeBridge.streamResolutions(camera)
        override fun sheetOpen(open: Boolean) = NativeBridge.setSheetOpen(open)
    }

    /** The canvas follows the picture's aspect; QuestActivity resizes the buffer with it. */
    @Volatile var videoAspect: Float = 16f / 9f

    private val s = FloatArray(Hud.SIZE)

    // Layout of this frame, canvas pixels.
    private var video = RectF()
    private var width = 0f
    private var height = 0f

    // Input of this frame.
    private var pointerX = -1f
    private var pointerY = -1f
    private var triggerDown = false
    private var click: FloatArray? = null // canvas x, y of a press not handled yet
    private var lastClickCount = -1

    // Interface state.
    /** The sheet over the picture, one at a time. */
    private enum class Sheet { NONE, CONNECTIONS, CONTROLS, PAYLOAD, ISOTHERM, VR }
    private var sheet = Sheet.NONE
    private var shownSheet = Sheet.NONE // the one being drawn, also while it fades out
    private fun toggle(which: Sheet) { sheet = if (sheet == which) Sheet.NONE else which }
    private var isoDraft: Int? = null // the Isotherm sheet's threshold being set, not sent yet
    private var streamCamera = STREAM_EO // whose stream the Camera sheet shows
    private val streamSizes = HashMap<Int, List<String>>() // per camera, read once from the core
    private var activeSlider: String? = null // the slider held with the trigger
    private val sliderValue = HashMap<String, Float>() // what each was last dragged to
    private var lastAiMs = 0L
    private var map = mapSettings
    private val bitmapPaint = Paint(Paint.FILTER_BITMAP_FLAG or Paint.ANTI_ALIAS_FLAG)
    /** Where the aircraft was last seen (degrees), for the panel's map download. */
    @Volatile var lastPosition: Pair<Double, Double>? = null
        private set
    private var heldZoom = 0
    private var noticeText = ""
    private var noticeUntilMs = 0L
    /** Where the top bar's LOG button was drawn (canvas units), for tests. */
    internal val logButton = RectF()
    /** The same for the top bar's named pills (Payload, Controls, VR) and the range finder's
     *  chip, which opens the Payload sheet, and that sheet's rows. */
    internal val cameraButton = RectF()
    internal val controlsButton = RectF()
    internal val vrButton = RectF()
    internal val lrfChip = RectF()
    /** The top bar's VIEW ONLY chip, empty unless a view-only profile is connected. */
    internal val viewOnlyChip = RectF()
    /** The gimbal rail's AI button; the thermal bar's ISO switch and the button that opens the
     *  Isotherm sheet; that sheet's and the VR sheet's rows. */
    internal val aiButton = RectF()
    internal val isoButton = RectF()
    internal val isoMoreButton = RectF()
    internal val isoOnOff = ArrayList<RectF>()
    internal val isoPresets = ArrayList<RectF>()
    internal val isoSteps = ArrayList<RectF>() // -10, -1, +1, +10
    internal val isoApply = RectF()
    internal val roomButtons = ArrayList<RectF>()
    internal val vrToggles = ArrayList<RectF>() // follows / stays, clutch, vignette
    internal val lrfButtons = ArrayList<RectF>()
    internal val streamCameraButtons = ArrayList<RectF>()
    internal val bitrateButtons = ArrayList<RectF>()
    internal val resolutionButtons = ArrayList<RectF>()
    private var grabbing = 0 // 1 moving the screen, 2 resizing it, with the trigger held
    private var viewOnly = false // this frame: the connected profile only watches
    private var darkWarned = false // the notice about head tracking in the dark was given
    private var dimLevel = 0.35f // what "dimmed" means, kept while the room is clear or dark

    // Animation: seconds since the last frame, and eased values that follow their targets.
    private var lastFrameMs = 0L
    private var dt = 0f
    private val hoverAmount = HashMap<String, Float>() // per control, 0..1
    private var railsAlpha = 1f
    private var railsSeenMs = 0L   // when the pointer was last on a rail
    private var sheetAmount = 0f   // Connections fading in
    private var sheetReported = false
    private val clip = Path()

    /** Moves `value` towards `target`, reaching it in about `seconds`. */
    private fun ease(value: Float, target: Float, seconds: Float): Float {
        if (!animated || seconds <= 0f) return target
        val step = dt / seconds
        return if (value < target) minOf(target, value + step) else maxOf(target, value - step)
    }

    // The tablet app's fonts: Space Grotesk for labels and figures, Manrope for body text,
    // and Material Icons (the desktop app's icon font: an icon is its name, as a ligature).
    private val grotesk600: Typeface = context.resources.getFont(R.font.space_grotesk_600)
    private val grotesk700: Typeface = context.resources.getFont(R.font.space_grotesk_700)
    private val grotesk500: Typeface = context.resources.getFont(R.font.space_grotesk_500)
    private val manrope500: Typeface = context.resources.getFont(R.font.manrope_500)
    private val manrope600: Typeface = context.resources.getFont(R.font.manrope_600)
    private val icons: Typeface = context.resources.getFont(R.font.material_icons)

    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 2f }
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = TEXT
        textSize = 24f
        typeface = grotesk600
        textAlign = Paint.Align.CENTER
    }
    private val icon = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = TEXT
        typeface = icons
        textAlign = Paint.Align.CENTER
        fontFeatureSettings = "'liga' 1"
    }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = TEXT
        textSize = 24f
        typeface = grotesk500
        fontFeatureSettings = "'tnum' 1" // tabular figures: telemetry does not jitter
    }
    private val caption = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 18f; color = TEXT_DIM; typeface = grotesk600; letterSpacing = 0.08f }
    private val body = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 20f; color = TEXT_DIM; typeface = manrope500 }
    private val shadowed = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = manrope600; setShadowLayer(4f, 0f, 0f, Color.BLACK) }

    fun notice(line: String) {
        synchronized(this) {
            noticeText = line
            noticeUntilMs = SystemClock.elapsedRealtime() + NOTICE_MS
        }
    }


    fun paint() {
        val target = surface ?: return
        if (!backend.snapshot(s)) return
        // Hardware canvas: the overlay is larger than a full HD screen and redrawn 30 times a
        // second. Software as a fallback.
        val canvas = try {
            target.lockHardwareCanvas()
        } catch (e: Exception) {
            try {
                target.lockCanvas(null)
            } catch (e2: Exception) {
                return
            }
        }
        try {
            canvas.drawColor(Color.TRANSPARENT, PorterDuff.Mode.CLEAR)
            frame(canvas)
        } finally {
            target.unlockCanvasAndPost(canvas)
        }
    }

    /** One frame onto any canvas (a test renders it to a bitmap). */
    fun paintOn(canvas: Canvas) {
        if (backend.snapshot(s)) frame(canvas)
    }

    private fun frame(canvas: Canvas) {
        val now = SystemClock.elapsedRealtime()
        dt = if (lastFrameMs == 0L) 0f else ((now - lastFrameMs) / 1000f).coerceIn(0f, 0.25f)
        lastFrameMs = now
        // Everything is laid out on a canvas WIDTH wide; the buffer may be denser (sharper
        // text at two metres).
        val scale = canvas.width / WIDTH.toFloat()
        canvas.save()
        canvas.scale(scale, scale)
        layout(canvas.width / scale, canvas.height / scale)
        readInput()
        draw(canvas)
        canvas.restore()
    }

    private fun on(i: Int) = s[i] >= 0.5f

    private fun layout(canvasWidth: Float, canvasHeight: Float) {
        width = canvasWidth
        height = canvasHeight
        val videoWidth = width / (1 + 2 * Hud.MARGIN_SIDE)
        val videoHeight = height / (1 + Hud.MARGIN_TOP + Hud.MARGIN_BOTTOM)
        val left = videoWidth * Hud.MARGIN_SIDE
        val top = videoHeight * Hud.MARGIN_TOP
        video = RectF(left, top, left + videoWidth, top + videoHeight)
    }

    private fun toCanvasX(x: Float) = video.left + x * video.width()
    private fun toCanvasY(y: Float) = video.top + y * video.height()

    private fun readInput() {
        if (on(Hud.POINTER_VALID)) {
            pointerX = toCanvasX(s[Hud.POINTER_X])
            pointerY = toCanvasY(s[Hud.POINTER_Y])
        } else {
            pointerX = -1f
            pointerY = -1f
        }
        triggerDown = on(Hud.TRIGGER_DOWN)
        val dim = s[Hud.ROOM_DIM]
        if (dim >= 0.03f && dim <= 0.97f) dimLevel = dim
        val count = s[Hud.CLICK_COUNT].toInt()
        click = if (lastClickCount >= 0 && count != lastClickCount) {
            floatArrayOf(toCanvasX(s[Hud.CLICK_X]), toCanvasY(s[Hud.CLICK_Y]))
        } else {
            null
        }
        lastClickCount = count
    }

    // MARK: Widgets (the tablet app's components, drawn by hand)

    private fun hover(r: RectF) = r.contains(pointerX, pointerY)

    /**
     * Glass: a translucent raised surface (the room and the picture show through), or the
     * brand gradient when active; `glow` (0..1) is how much the pointer lights it.
     */
    private fun surface(c: Canvas, r: RectF, radius: Float, active: Boolean, glow: Float, tint: Int? = null) {
        if (active && tint == null) {
            fill.shader = LinearGradient(r.left, r.top, r.right, r.bottom, intArrayOf(MAGENTA, FUCHSIA, PURPLE), null, Shader.TileMode.CLAMP)
        } else if (active) {
            fill.color = tint!!
        } else {
            // Lighter at the top, like light falling on glass.
            fill.shader = LinearGradient(0f, r.top, 0f, r.bottom, GLASS_TOP, GLASS_BOTTOM, Shader.TileMode.CLAMP)
        }
        c.drawRoundRect(r, radius, radius, fill)
        fill.shader = null
        if (glow > 0.01f && pointerX >= 0f) {
            // A soft light that follows the pointer inside the control.
            clip.rewind()
            clip.addRoundRect(r, radius, radius, Path.Direction.CW)
            c.save()
            c.clipPath(clip)
            fill.shader = RadialGradient(pointerX, pointerY, 120f, Color.argb((70 * glow).toInt(), 255, 255, 255), Color.TRANSPARENT, Shader.TileMode.CLAMP)
            c.drawRect(r, fill)
            fill.shader = null
            c.restore()
        }
        stroke.color = Color.argb((26 + 150 * glow).toInt(), 255, 255, 255)
        stroke.strokeWidth = 1.5f + glow
        c.drawRoundRect(r, radius, radius, stroke)
        stroke.strokeWidth = 2f
    }

    /**
     * One interactive control: eases its hover light, shrinks a little while the trigger is
     * held on it (as the tablet's buttons do under a finger), draws its surface and then its
     * content. True when it was pressed this frame.
     */
    private inline fun control(
        c: Canvas, r: RectF, radius: Float, key: String, active: Boolean, enabled: Boolean, tint: Int?,
        content: () -> Unit,
    ): Boolean {
        val hovered = enabled && hover(r)
        val glow = ease(hoverAmount[key] ?: 0f, if (hovered) 1f else 0f, 0.12f)
        hoverAmount[key] = glow
        val held = hovered && triggerDown
        c.save()
        if (held) c.scale(0.94f, 0.94f, r.centerX(), r.centerY())
        surface(c, r, radius, active || (held && tint == null), glow, tint)
        content()
        c.restore()
        return pressed(r, enabled)
    }

    private fun pressed(r: RectF, enabled: Boolean): Boolean {
        val p = click
        if (enabled && p != null && r.contains(p[0], p[1])) {
            click = null
            return true
        }
        return false
    }

    private fun fitLabel(title: String, maxWidth: Float, start: Float) {
        var size = start
        label.textSize = size
        while (size > 12f && label.measureText(title) > maxWidth) {
            size -= 1f
            label.textSize = size
        }
    }

    /** RailButton: an icon over an uppercase label. True when pressed this frame. */
    private fun railButton(
        c: Canvas, r: RectF, iconName: String, title: String?, active: Boolean = false,
        enabled: Boolean = true, tint: Int? = null, iconColor: Int = TEXT,
    ): Boolean = control(c, r, RADIUS, "rail:$iconName:${r.left.toInt()}:${r.top.toInt()}", active, enabled, tint) {
        icon.color = if (!enabled) TEXT_OFF else if (active) TEXT else iconColor
        icon.textSize = if (title != null) 38f else 44f
        val iconBaseline = if (title != null) r.centerY() + 6f else r.centerY() + 22f
        c.drawText(iconName, r.centerX(), iconBaseline, icon)
        if (title != null) {
            label.typeface = grotesk600
            label.color = if (enabled) TEXT else TEXT_OFF
            fitLabel(title.uppercase(Locale.US), r.width() - 10f, 18f)
            c.drawText(title.uppercase(Locale.US), r.centerX(), r.bottom - 12f, label)
        }
    }

    /** A rail button that acts while the trigger is held on it (HoldButton). */
    private fun holdButton(c: Canvas, r: RectF, iconName: String, enabled: Boolean): Boolean {
        val down = enabled && triggerDown && hover(r)
        railButton(c, r, iconName, null, active = down, enabled = enabled)
        return down
    }

    /** A text button (sheets). */
    private fun button(c: Canvas, r: RectF, title: String, active: Boolean = false, enabled: Boolean = true, tint: Int? = null, color: Int = TEXT): Boolean =
        control(c, r, RADIUS, "button:$title:${r.left.toInt()}:${r.top.toInt()}", active, enabled, tint) {
            label.typeface = grotesk600
            label.color = if (enabled) color else TEXT_OFF
            fitLabel(title, r.width() - 16f, 22f)
            c.drawText(title, r.centerX(), r.centerY() + label.textSize * 0.35f, label)
        }

    /** IconPill of the top bar. */
    private fun iconPill(c: Canvas, r: RectF, iconName: String, active: Boolean = false): Boolean =
        control(c, r, r.height() / 2, "pill:$iconName", active, true, null) {
            icon.color = TEXT
            icon.textSize = 34f
            c.drawText(iconName, r.centerX(), r.centerY() + 17f, icon)
        }

    /** The glass panel behind every control group: translucent, lit from above, with a soft shadow. */
    private fun panel(c: Canvas, r: RectF, radius: Float = 26f) {
        fill.setShadowLayer(18f, 0f, 6f, Color.argb(110, 0, 0, 0))
        fill.shader = LinearGradient(0f, r.top, 0f, r.bottom, PANEL_TOP, PANEL_BOTTOM, Shader.TileMode.CLAMP)
        c.drawRoundRect(r, radius, radius, fill)
        fill.shader = null
        fill.clearShadowLayer()
        stroke.color = STROKE
        stroke.strokeWidth = 1.5f
        c.drawRoundRect(r, radius, radius, stroke)
        // The highlight along the top edge.
        stroke.color = Color.argb(46, 255, 255, 255)
        c.drawLine(r.left + radius, r.top + 1f, r.right - radius, r.top + 1f, stroke)
        stroke.strokeWidth = 2f
    }

    /** StatusChip: an icon and a figure in a pill. Returns the x after it. */
    private fun chip(c: Canvas, x: Float, mid: Float, value: String, iconName: String? = null, color: Int = TEXT_DIM, dot: Int? = null): Float {
        text.textSize = 22f
        val textWidth = text.measureText(value)
        val lead = if (iconName != null) 34f else if (dot != null) 24f else 0f
        val r = RectF(x, mid - 22f, x + 18f + lead + textWidth + 18f, mid + 22f)
        fill.shader = LinearGradient(0f, r.top, 0f, r.bottom, PANEL_TOP, PANEL_BOTTOM, Shader.TileMode.CLAMP)
        c.drawRoundRect(r, 22f, 22f, fill)
        fill.shader = null
        stroke.color = STROKE
        stroke.strokeWidth = 1.5f
        c.drawRoundRect(r, 22f, 22f, stroke)
        stroke.strokeWidth = 2f
        if (iconName != null) {
            icon.color = color
            icon.textSize = 26f
            c.drawText(iconName, r.left + 18f + 13f, mid + 13f, icon)
        } else if (dot != null) {
            fill.color = dot
            c.drawCircle(r.left + 18f + 7f, mid, 7f, fill)
        }
        text.color = color
        c.drawText(value, r.left + 18f + lead, mid + 8f, text)
        return r.right + 10f
    }

    private fun send(command: Int, a: Float = 0f, b: Float = 0f) = backend.command(command, a, b)

    // MARK: Frame

    private fun draw(c: Canvas) {
        val connected = on(Hud.CONNECTED)
        val link = on(Hud.LINK_UP)
        val now = SystemClock.elapsedRealtime()
        // A view-only profile (a second seat beside the operator's): the picture and its
        // instruments, no control of the payload. The sheets that only set the payload close.
        viewOnly = connected && on(Hud.VIEW_ONLY)
        if (viewOnly && (sheet == Sheet.PAYLOAD || sheet == Sheet.ISOTHERM)) sheet = Sheet.NONE
        if (viewOnly && heldZoom != 0) heldZoom = 0

        // The clear view (menu button, or its pill): the picture with its warnings and the
        // attitude dial; nothing else. Whatever was held is let go.
        val pictureOnly = on(Hud.PICTURE_ONLY)
        if (pictureOnly) {
            sheet = Sheet.NONE
            if (heldZoom != 0) {
                heldZoom = 0
                send(Cmd.ZOOM, 0f)
            }
            if (grabbing != 0) {
                grabbing = 0
                send(Cmd.GRAB, 0f)
            }
        }
        drawPicture(c, connected)
        drawMap(c)
        drawTopBar(c, connected, link, pictureOnly)
        if (pictureOnly) {
            drawAttitude(c)
        } else {
            drawInterface(c, link, now)
        }
        drawSheetAndPointer(c, connected, link)
    }

    /** Rails, bottom bar, dial and handles: everything the clear view hides. */
    private fun drawInterface(c: Canvas, link: Boolean, now: Long) {
        // The rails step back while nobody points at them (the picture is what matters in
        // flight) and come back at once under the pointer.
        val onRail = pointerX >= 0f && pointerY >= video.top && pointerY <= video.bottom &&
            (pointerX < video.left || pointerX > video.right)
        if (onRail || railsSeenMs == 0L) railsSeenMs = now
        val railsTarget = if (now - railsSeenMs < RAILS_STAY_MS) 1f else RAILS_RESTING_ALPHA
        railsAlpha = ease(railsAlpha, railsTarget, if (railsTarget > railsAlpha) 0.15f else 0.8f)
        if (viewOnly) {
            // Both rails only command the payload (as on the tablets, which show no controls).
            aiButton.setEmpty()
        } else {
            val layer = if (railsAlpha < 0.995f) c.saveLayerAlpha(0f, video.top - 4f, width, video.bottom + 4f, (railsAlpha * 255).toInt()) else -1
            drawCameraRail(c, link)
            drawGimbalRail(c, link)
            if (layer >= 0) c.restoreToCount(layer)
        }

        drawBottomBar(c, link)
        drawAttitude(c)
        drawHandles(c)
    }

    private fun drawSheetAndPointer(c: Canvas, connected: Boolean, link: Boolean) {
        // Connections fades in and its layer comes forward (the native side moves it).
        val open = sheet != Sheet.NONE
        if (sheet != Sheet.CONTROLS) activeSlider = null
        if (sheet != Sheet.ISOTHERM) isoDraft = null
        sheetAmount = ease(sheetAmount, if (open) 1f else 0f, 0.15f)
        val sheetVisible = open || sheetAmount > 0.01f
        if (sheetVisible != sheetReported) {
            sheetReported = sheetVisible
            backend.sheetOpen(sheetVisible)
        }
        if (sheetVisible) {
            val amount = if (open) maxOf(sheetAmount, 0.02f) else sheetAmount
            val layer = c.saveLayerAlpha(video.left, video.top, video.right, video.bottom, (amount * 255).toInt())
            // The picture steps back behind the sheet.
            fill.color = Color.argb(120, 0, 0, 0)
            val corner = PICTURE_CORNER * video.width()
            c.drawRoundRect(video, corner, corner, fill)
            // While it fades out, the sheet that was open stays the one drawn.
            if (open) shownSheet = sheet
            when (shownSheet) {
                Sheet.CONTROLS -> drawControls(c)
                Sheet.PAYLOAD -> drawCamera(c, link)
                Sheet.ISOTHERM -> drawIsotherm(c, link)
                Sheet.VR -> drawVr(c)
                else -> drawConnections(c, connected)
            }
            c.restoreToCount(layer)
        }

        // A press nothing took: on the picture it tracks the object there, like a tap.
        val pressed = click
        if (pressed != null && !open && link && !viewOnly && video.contains(pressed[0], pressed[1])) {
            send(Cmd.TRACK_AT, (pressed[0] - video.left) / video.width(), (pressed[1] - video.top) / video.height())
        }
        click = null

        // Where the ray lands: a soft halo in the accent colour around a bright ring.
        if (pointerX >= 0f) {
            fill.shader = RadialGradient(pointerX, pointerY, 34f, Color.argb(120, 0xEE, 0x49, 0xA7), Color.TRANSPARENT, Shader.TileMode.CLAMP)
            c.drawCircle(pointerX, pointerY, 34f, fill)
            fill.shader = null
            stroke.color = TEXT
            stroke.strokeWidth = 3f
            c.drawCircle(pointerX, pointerY, if (triggerDown) 7f else 10f, stroke)
            stroke.strokeWidth = 2f
        }
    }

    private fun drawPicture(c: Canvas, connected: Boolean) {
        val w = video.width()
        val h = video.height()
        // A thin frame on the picture's rounded edge (the native side rounds the video itself).
        val corner = PICTURE_CORNER * w
        stroke.color = Color.argb(60, 255, 255, 255)
        stroke.strokeWidth = 2f
        c.drawRoundRect(RectF(video.left + 1f, video.top + 1f, video.right - 1f, video.bottom - 1f), corner, corner, stroke)
        if (on(Hud.BOX_VALID)) {
            stroke.color = MAGENTA
            stroke.strokeWidth = 4f
            c.drawRect(RectF(video.left + s[Hud.BOX_X] * w, video.top + s[Hud.BOX_Y] * h,
                video.left + (s[Hud.BOX_X] + s[Hud.BOX_W]) * w, video.top + (s[Hud.BOX_Y] + s[Hud.BOX_H]) * h), stroke)
        }
        val detections = s[Hud.DETECTION_COUNT].toInt().coerceIn(0, Hud.MAX_DETECTIONS)
        stroke.color = OK
        stroke.strokeWidth = 3f
        for (k in 0 until detections) {
            val base = Hud.DETECTIONS + k * Hud.DETECTION_STRIDE
            val left = video.left + s[base] * w
            val top = video.top + s[base + 1] * h
            c.drawRect(RectF(left, top, left + s[base + 2] * w, top + s[base + 3] * h), stroke)
            shadowed.textSize = 20f
            shadowed.color = OK
            c.drawText("${DetectionLabels.name(s[base + 4].toInt())} ${(s[base + 5] * 100).toInt()}%", left + 4f, top - 6f, shadowed)
        }
        stroke.strokeWidth = 2f

        // Video badge, top centre, one at a time (most urgent first), as on the tablets.
        val badge = when {
            !connected -> null
            !on(Hud.LINK_UP) -> "NO LINK"
            !on(Hud.VIDEO_ACTIVE) -> "VIDEO RECONNECTING…"
            on(Hud.LAG_STALE) -> String.format(Locale.US, "VIDEO %.1f s BEHIND", s[Hud.LAG_MS] / 1000f)
            else -> null
        }
        if (badge != null) {
            label.textSize = 26f
            val half = label.measureText(badge) / 2 + 20f
            val r = RectF(video.centerX() - half, video.top + 14f, video.centerX() + half, video.top + 58f)
            fill.color = WARNING
            c.drawRoundRect(r, RADIUS, RADIUS, fill)
            label.color = Color.BLACK
            c.drawText(badge, r.centerX(), r.centerY() + 9f, label)
        }
        // Warnings at the bottom of the picture, where the operator is looking, stacked.
        var bannerBottom = video.bottom - 20f
        fun banner(line: String, background: Int, foreground: Int) {
            label.typeface = grotesk600
            label.textSize = 24f
            val half = label.measureText(line) / 2 + 20f
            val r = RectF(video.centerX() - half, bannerBottom - 44f, video.centerX() + half, bannerBottom)
            fill.color = background
            c.drawRoundRect(r, RADIUS, RADIUS, fill)
            label.color = foreground
            c.drawText(line, r.centerX(), r.centerY() + 8f, label)
            bannerBottom = r.top - 8f
        }
        // Head tracking stopped by its own guard.
        val fault = s[Hud.HEAD_FAULT].toInt()
        if (fault != 0 && s[Hud.HEAD_MODE] >= 0.5f) {
            banner(when (fault) {
                1 -> "HEAD TRACKING STOPPED · the gimbal did not move"
                3 -> "HEAD TRACKING · angles need Gimbal v2 or the gimbal manager"
                else -> "HEAD TRACKING STOPPED · the gimbal moved away"
            }, DANGER, TEXT)
        }
        // The pan is close to its mechanical stop (±320°): which way unwinds it.
        if (on(Hud.GIMBAL_VALID) && on(Hud.PAN_NEAR_LIMIT)) {
            val pan = s[Hud.PAN]
            banner(String.format(Locale.US, "GIMBAL NEAR ITS PAN LIMIT · %+.0f° · turn back %s", pan, if (pan > 0f) "left" else "right"),
                WARNING, Color.BLACK)
        }
        // The Herelink's radio link, critical or gone: what comes before a cut (weak is only the
        // chip's colour in the top bar).
        when (s[Hud.RADIO_LEVEL].toInt()) {
            RADIO_CRITICAL -> banner(String.format(Locale.US, "RADIO LINK CRITICAL · SNR %d dB · RSSI %d dBm",
                s[Hud.RADIO_SNR_DB].toInt(), s[Hud.RADIO_RSSI_DBM].toInt()), DANGER, TEXT)
            RADIO_LOST -> banner("RADIO LINK LOST · no status from the Herelink", DANGER, TEXT)
        }
        // Notices: top right of the picture, beside the gimbal rail.
        val notice = synchronized(this) { if (SystemClock.elapsedRealtime() < noticeUntilMs) noticeText else "" }
        if (notice.isNotEmpty()) {
            shadowed.textSize = 22f
            val shown = if (notice.length > 64) notice.take(63) + "…" else notice
            val tw = shadowed.measureText(shown)
            val r = RectF(video.right - tw - 36f, video.top + 14f, video.right - 12f, video.top + 54f)
            fill.color = Color.argb(200, 20, 21, 28)
            c.drawRoundRect(r, RADIUS, RADIUS, fill)
            shadowed.color = MAGENTA
            c.drawText(shown, r.left + 12f, r.centerY() + 8f, shadowed)
        }
    }

    private fun setMap(settings: MapSettings) {
        map = settings
        onMap(settings)
    }

    /**
     * A small map in the picture's bottom right corner: north up, the aircraft in the middle
     * turned to its heading, the camera's cone, and the point the camera looks at when the
     * payload works it out. Translucent until pointed at, and it can be put away. The tiles
     * come from the headset's own store (there is no internet on the payload's Wi-Fi).
     */
    private fun drawMap(c: Canvas) {
        val source = tiles ?: return
        val hasPosition = on(Hud.VEHICLE_POSITION_VALID)
        val lat = (s[Hud.VEHICLE_LAT_HI].toDouble() * 65536.0 + s[Hud.VEHICLE_LAT_LO]) / 1e7
        val lon = (s[Hud.VEHICLE_LON_HI].toDouble() * 65536.0 + s[Hud.VEHICLE_LON_LO]) / 1e7
        if (hasPosition) lastPosition = lat to lon

        if (!map.visible) {
            // Put away: a faint pill in the corner brings it back.
            val pill = RectF(video.right - 16f - 64f, video.bottom - 16f - 52f, video.right - 16f, video.bottom - 16f)
            val layer = if (hover(pill)) -1 else c.saveLayerAlpha(pill.left - 4f, pill.top - 4f, pill.right + 4f, pill.bottom + 4f, 120)
            if (iconPill(c, pill, "map")) setMap(map.copy(visible = true))
            if (layer >= 0) c.restoreToCount(layer)
            return
        }
        val r = RectF(video.right - 16f - MAP_SIZE, video.bottom - 16f - MAP_SIZE, video.right - 16f, video.bottom - 16f)
        val hovered = hover(r)
        val layer = c.saveLayerAlpha(r.left - 2f, r.top - 2f, r.right + 2f, r.bottom + 2f, if (hovered) 255 else MAP_ALPHA)
        clip.rewind()
        clip.addRoundRect(r, 22f, 22f, Path.Direction.CW)
        c.save()
        c.clipPath(clip)
        fill.color = Color.rgb(0x14, 0x15, 0x1C)
        c.drawRect(r, fill)
        val cx = r.centerX()
        val cy = r.centerY()
        if (hasPosition) {
            val z = map.zoom
            val n = 1 shl z
            val tx = TileMath.x(lon, z)
            val ty = TileMath.y(lat, z)
            val half = MAP_SIZE / 2 / TILE_DRAW
            var shown = 0
            stroke.color = STROKE
            stroke.strokeWidth = 1f
            for (col in Math.floor(tx - half).toInt()..Math.floor(tx + half).toInt()) {
                for (row in Math.floor(ty - half).toInt()..Math.floor(ty + half).toInt()) {
                    val left = cx + ((col - tx) * TILE_DRAW).toFloat()
                    val top = cy + ((row - ty) * TILE_DRAW).toFloat()
                    val cell = RectF(left, top, left + TILE_DRAW + 0.5f, top + TILE_DRAW + 0.5f)
                    val bitmap = if (row in 0 until n) source(map.style, TileId(z, Math.floorMod(col, n), row)) else null
                    if (bitmap != null) {
                        c.drawBitmap(bitmap, null, cell, bitmapPaint)
                        shown++
                    } else {
                        c.drawRect(cell, stroke) // a grid where there is no tile: the scale still reads
                    }
                }
            }
            stroke.strokeWidth = 2f
            if (shown == 0) {
                body.textSize = 15f
                body.color = TEXT_DIM
                body.textAlign = Paint.Align.CENTER
                c.drawText("No map stored here", cx, r.top + 62f, body)
                c.drawText("download it on the 2D panel", cx, r.top + 82f, body)
                body.textAlign = Paint.Align.LEFT
            }
            val pixelsPerMetre = (TILE_DRAW / 256.0 / TileMath.metresPerPixel(lat, z)).toFloat()
            // Where the camera looks: the cone from the aircraft, and the payload's target point.
            if (on(Hud.GIMBAL_VALID) && on(Hud.YAW_NORTH_VALID)) {
                val bearing = s[Hud.YAW_NORTH]
                val halfFov = ((if (s[Hud.HFOV] > 0f) s[Hud.HFOV] else 30f) / 2).coerceIn(3f, 40f)
                val length = MAP_SIZE * 0.4f
                val cone = Path()
                cone.moveTo(cx, cy)
                cone.arcTo(RectF(cx - length, cy - length, cx + length, cy + length), bearing - halfFov - 90f, halfFov * 2)
                cone.close()
                fill.shader = RadialGradient(cx, cy, length, Color.argb(150, 0xEE, 0x49, 0xA7), Color.argb(20, 0xC2, 0x18, 0x8F), Shader.TileMode.CLAMP)
                c.drawPath(cone, fill)
                fill.shader = null
                stroke.color = MAGENTA
                stroke.strokeWidth = 1.5f
                c.drawPath(cone, stroke)
                stroke.strokeWidth = 2f
            }
            if (on(Hud.TARGET_VALID)) {
                val x = cx + s[Hud.TARGET_EAST_M] * pixelsPerMetre
                val y = cy - s[Hud.TARGET_NORTH_M] * pixelsPerMetre
                stroke.color = TEXT
                stroke.strokeWidth = 3f
                c.drawCircle(x, y, 9f, stroke)
                c.drawLine(x - 15f, y, x - 5f, y, stroke)
                c.drawLine(x + 5f, y, x + 15f, y, stroke)
                c.drawLine(x, y - 15f, x, y - 5f, stroke)
                c.drawLine(x, y + 5f, x, y + 15f, stroke)
                stroke.strokeWidth = 2f
            }
            // The aircraft, turned to its heading (a dot when the heading is not known).
            if (on(Hud.HEADING_VALID)) {
                val size = 24f
                val shape = Path()
                val outline = AIRCRAFT + AIRCRAFT.reversed().drop(1).dropLast(1).map { -it.first to it.second }
                outline.forEachIndexed { k, p ->
                    if (k == 0) shape.moveTo(cx + p.first * size, cy - p.second * size) else shape.lineTo(cx + p.first * size, cy - p.second * size)
                }
                shape.close()
                c.save()
                c.rotate(s[Hud.HEADING], cx, cy)
                fill.color = TEXT
                c.drawPath(shape, fill)
                stroke.color = Color.argb(220, 0x0A, 0x0B, 0x10)
                stroke.strokeWidth = 2f
                c.drawPath(shape, stroke)
                c.restore()
            } else {
                fill.color = TEXT
                c.drawCircle(cx, cy, 7f, fill)
            }
        } else {
            body.textSize = 16f
            body.color = TEXT_DIM
            body.textAlign = Paint.Align.CENTER
            c.drawText("No aircraft position", cx, cy + 6f, body)
            body.textAlign = Paint.Align.LEFT
        }
        // North is up; the heading as a figure, and who the map is by.
        shadowed.textSize = 15f
        shadowed.color = MAGENTA
        c.drawText("N ↑", r.left + 12f, r.top + 24f, shadowed)
        if (on(Hud.HEADING_VALID)) {
            shadowed.color = TEXT
            c.drawText(String.format(Locale.US, "HDG %03d°", Math.round(s[Hud.HEADING]) % 360), r.left + 52f, r.top + 24f, shadowed)
        }
        shadowed.textSize = 11f
        shadowed.color = TEXT_DIM
        c.drawText(if (map.satellite) map.satelliteCredit else map.streetCredit, r.left + 10f, r.bottom - 8f, shadowed)
        c.restore()
        stroke.color = Color.argb(70, 255, 255, 255)
        stroke.strokeWidth = 1.5f
        c.drawRoundRect(r, 22f, 22f, stroke)
        stroke.strokeWidth = 2f
        c.restoreToCount(layer)

        // Its buttons, only while it is pointed at: put away, satellite / street, closer, further.
        if (hovered) {
            var right = r.right - 8f
            fun small(iconName: String): Boolean {
                val b = RectF(right - 46f, r.top + 8f, right, r.top + 54f)
                right = b.left - 6f
                return control(c, b, 23f, "map:$iconName", false, true, null) {
                    icon.color = TEXT
                    icon.textSize = 26f
                    c.drawText(iconName, b.centerX(), b.centerY() + 13f, icon)
                }
            }
            if (small("close")) setMap(map.copy(visible = false))
            if (small(if (map.satellite) "map" else "satellite")) setMap(map.copy(style = if (map.satellite) "street" else "satellite"))
            if (small("add") && map.zoom < TileMath.MAX_ZOOM) setMap(map.copy(zoom = map.zoom + 1))
            if (small("remove") && map.zoom > TileMath.MIN_ZOOM) setMap(map.copy(zoom = map.zoom - 1))
        }
        // A press on the map is the map's, never a track on the picture under it.
        val p = click
        if (p != null && r.contains(p[0], p[1])) click = null
    }

    /** REC and the pill that brings the interface back: all the clear view keeps up here. */
    private fun drawClearTopBar(c: Canvas, mid: Float) {
        if (on(Hud.RECORDING)) {
            val secs = (s[Hud.RECORDING_TIME_MS] / 1000f).toInt()
            chip(c, video.left, mid, String.format(Locale.US, "REC %02d:%02d", secs / 60, secs % 60), color = TEXT, dot = DANGER)
        }
        val pill = RectF(width - 16f - 72f - 10f - 72f, mid - 26f, width - 16f - 72f - 10f, mid + 26f)
        // Faint until pointed at: it is the way back, not something to look at.
        val layer = if (hover(pill)) -1 else c.saveLayerAlpha(pill.left - 4f, pill.top - 4f, pill.right + 4f, pill.bottom + 4f, 110)
        if (iconPill(c, pill, "fullscreen_exit")) send(Cmd.PICTURE_ONLY, 0f)
        if (layer >= 0) c.restoreToCount(layer)
    }

    private fun drawTopBar(c: Canvas, connected: Boolean, link: Boolean, pictureOnly: Boolean) {
        val mid = video.top / 2
        if (pictureOnly) {
            drawClearTopBar(c, mid)
            return
        }
        // Wordmark, then the link pill: the profile's name opens Connections.
        label.typeface = grotesk700
        label.textSize = 30f
        label.color = MAGENTA
        label.textAlign = Paint.Align.LEFT
        c.drawText("IMAGO", 16f, mid + 11f, label)
        val wordmark = label.measureText("IMAGO")
        label.textAlign = Paint.Align.CENTER

        val name = profileNames.getOrNull(s[Hud.PROFILE_INDEX].toInt()) ?: "—"
        val shown = if (name.length > 24) name.take(23) + "…" else name
        val state = if (link) "" else if (connected) "waiting for payload" else "off"
        text.textSize = 22f
        body.textSize = 19f
        val pillWidth = 18f + 24f + text.measureText(shown) + (if (state.isEmpty()) 0f else 12f + body.measureText(state)) + 18f
        val pill = RectF(16f + wordmark + 18f, mid - 24f, 16f + wordmark + 18f + pillWidth, mid + 24f)
        val pillGlow = ease(hoverAmount["profile"] ?: 0f, if (hover(pill)) 1f else 0f, 0.12f)
        hoverAmount["profile"] = pillGlow
        surface(c, pill, 24f, sheet == Sheet.CONNECTIONS, pillGlow)
        fill.color = if (link) OK else WARNING
        c.drawCircle(pill.left + 25f, mid, 7f, fill)
        text.color = TEXT
        c.drawText(shown, pill.left + 42f, mid + 8f, text)
        if (state.isNotEmpty()) {
            body.color = TEXT_DIM
            c.drawText(state, pill.left + 42f + text.measureText(shown) + 12f, mid + 7f, body)
        }
        if (pressed(pill, true)) toggle(Sheet.CONNECTIONS)

        // The log button, always at hand beside the profile: one press records the session's
        // MAVLink to a new .tlog, another stops it; the dot and the time say it is running.
        val logging = on(Hud.LOG_RECORDING)
        val logTitle = if (logging) "LOG " + clock(s[Hud.LOG_SECONDS]) else "LOG"
        text.textSize = 22f
        logButton.set(pill.right + 12f, mid - 24f, pill.right + 12f + 18f + 24f + text.measureText(logTitle) + 18f, mid + 24f)
        val logPressed = control(c, logButton, 24f, "log", false, connected, null) {
            fill.color = if (logging) DANGER else TEXT_OFF
            c.drawCircle(logButton.left + 25f, mid, 7f, fill)
            text.textSize = 22f
            text.color = if (!connected) TEXT_OFF else if (logging) TEXT else TEXT_DIM
            c.drawText(logTitle, logButton.left + 42f, mid + 8f, text)
        }
        if (logPressed) send(Cmd.LOG, if (logging) 0f else 1f)

        // Pills at the right, from the edge: exit, clear view, then the three sheets with their
        // names (Controls: the stick; Payload: range finder and stream; VR: room, screen and
        // comfort). Icons alone were guessed at (the range finder sat behind a video camera).
        var right = width - 16f
        val exit = RectF(right - 72f, mid - 26f, right, mid + 26f)
        if (iconPill(c, exit, "close")) onExit()
        right = exit.left - 10f
        val clear = RectF(right - 72f, mid - 26f, right, mid + 26f)
        if (iconPill(c, clear, "fullscreen")) send(Cmd.PICTURE_ONLY, 1f)
        right = clear.left - 10f
        controlsButton.set(namedPillRect(right, mid, "Controls"))
        if (namedPill(c, controlsButton, "tune", "Controls", sheet == Sheet.CONTROLS)) toggle(Sheet.CONTROLS)
        right = controlsButton.left - 10f
        if (viewOnly) {
            cameraButton.setEmpty() // its sheet only sets the payload
        } else {
            cameraButton.set(namedPillRect(right, mid, "Payload"))
            if (namedPill(c, cameraButton, "photo_camera", "Payload", sheet == Sheet.PAYLOAD)) toggle(Sheet.PAYLOAD)
            right = cameraButton.left - 10f
        }
        vrButton.set(namedPillRect(right, mid, "VR"))
        if (namedPill(c, vrButton, "view_in_ar", "VR", sheet == Sheet.VR)) toggle(Sheet.VR)

        // Status chips between the log button and the pills, most needed first: what does not
        // fit whole is left out (REC once fell off the end, 2026-11-18). The range finder's
        // chip opens the Payload sheet, where its rate is set.
        val limit = vrButton.left - 12f
        var x = logButton.right + 14f
        fun fits(value: String, lead: Boolean) = x + chipWidth(value, lead) <= limit
        // First, so it is never the chip left out: why there are no controls.
        viewOnlyChip.setEmpty()
        if (viewOnly && fits(VIEW_ONLY_CHIP, true)) {
            val left = x
            x = chip(c, x, mid, VIEW_ONLY_CHIP, "visibility", TEXT)
            viewOnlyChip.set(left, mid - 22f, x - 10f, mid + 22f)
        }
        if (on(Hud.RECORDING)) {
            val secs = (s[Hud.RECORDING_TIME_MS] / 1000f).toInt()
            val rec = String.format(Locale.US, "REC %02d:%02d", secs / 60, secs % 60)
            if (fits(rec, true)) x = chip(c, x, mid, rec, color = TEXT, dot = DANGER)
        }
        // A view-only seat never holds the gimbal manager: someone else in control is the norm.
        if (!viewOnly && s[Hud.GIMBAL_CONTROL].toInt() == 2 && fits("OTHER IN CONTROL", true)) {
            x = chip(c, x, mid, "OTHER IN CONTROL", "control_camera", WARNING)
        }
        radioChipText()?.let { (value, iconName, color) -> if (fits(value, true)) x = chip(c, x, mid, value, iconName, color) }
        lrfChip.setEmpty()
        if (link) {
            val lrf = when {
                on(Hud.LRF_VALID) -> String.format(Locale.US, "%.0f m", s[Hud.LRF_RANGE_M])
                s[Hud.LRF_MODE].toInt() == 3 -> "LRF off"
                else -> "LRF —"
            }
            if (fits(lrf, true)) {
                val left = x
                x = chip(c, x, mid, lrf, "gps_fixed", if (on(Hud.LRF_VALID)) TEXT_DIM else TEXT_OFF)
                lrfChip.set(left, mid - 22f, x - 10f, mid + 22f)
                if (pressed(lrfChip, !viewOnly)) sheet = Sheet.PAYLOAD
            }
        }
        if (on(Hud.STORAGE_VALID)) {
            val sd = String.format(Locale.US, "%.0f GB", s[Hud.STORAGE_FREE_MIB] / 1024f)
            if (fits(sd, true)) x = chip(c, x, mid, sd, "sd_card")
        }
        if (on(Hud.VIDEO_ACTIVE)) {
            val fps = String.format(Locale.US, "%.0f fps  %.1f Mb/s", s[Hud.FPS], s[Hud.BITRATE_KBPS] / 1000f)
            if (fits(fps, true)) chip(c, x, mid, fps, "speed")
        }
    }

    /** A pill with an icon and its name, ending at `right`. */
    private fun namedPillRect(right: Float, mid: Float, title: String): RectF {
        label.typeface = grotesk600
        label.textSize = 20f
        val w = 18f + 30f + 8f + label.measureText(title.uppercase(Locale.US)) + 20f
        return RectF(right - w, mid - 26f, right, mid + 26f)
    }

    private fun namedPill(c: Canvas, r: RectF, iconName: String, title: String, active: Boolean): Boolean =
        control(c, r, r.height() / 2, "pill:$iconName", active, true, null) {
            icon.color = TEXT
            icon.textSize = 30f
            c.drawText(iconName, r.left + 18f + 15f, r.centerY() + 15f, icon)
            label.typeface = grotesk600
            label.textSize = 20f
            label.color = TEXT
            label.textAlign = Paint.Align.LEFT
            c.drawText(title.uppercase(Locale.US), r.left + 18f + 30f + 8f, r.centerY() + 7f, label)
            label.textAlign = Paint.Align.CENTER
        }

    /** How wide `chip` draws a value (with an icon or a dot in front, or neither). */
    private fun chipWidth(value: String, lead: Boolean): Float {
        text.textSize = 22f
        return 18f + (if (lead) 34f else 0f) + text.measureText(value) + 18f + 10f
    }

    /** mm:ss, or h:mm:ss from an hour on. */
    private fun clock(seconds: Float): String {
        val t = seconds.toInt().coerceAtLeast(0)
        return if (t >= 3600) String.format(Locale.US, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60)
               else String.format(Locale.US, "%02d:%02d", t / 60, t % 60)
    }

    /** 0 the room as it is, 1 dimmed, 2 dark. */
    private fun roomState(): Int {
        val dim = s[Hud.ROOM_DIM]
        return if (dim < 0.03f) 0 else if (dim > 0.97f) 2 else 1
    }

    private fun setRoom(state: Int) {
        send(Cmd.ROOM_DIM, when (state) {
            0 -> 0f
            2 -> 1f
            else -> dimLevel
        })
    }


    /** Rail geometry: a translucent panel with two columns of rail buttons and captions. */
    private inner class Rail(val left: Float, val right: Float) {
        var y = video.top + 10f
        private val pad = 12f
        fun begin(c: Canvas, bottom: Float) = panel(c, RectF(left + 8f, video.top, right - 8f, bottom))
        fun caption(c: Canvas, title: String) {
            caption.textSize = 15f
            caption.color = TEXT_OFF
            c.drawText(title, left + 8f + pad + 2f, y + 18f, caption)
            y += 26f
        }
        fun row(heightPx: Float = BUTTON): RectF {
            val r = RectF(left + 8f + pad, y, right - 8f - pad, y + heightPx)
            y += heightPx + 8f
            return r
        }
        fun pair(heightPx: Float = BUTTON): Pair<RectF, RectF> {
            val mid = (left + right) / 2
            val a = RectF(left + 8f + pad, y, mid - 4f, y + heightPx)
            val b = RectF(mid + 4f, y, right - 8f - pad, y + heightPx)
            y += heightPx + 8f
            return a to b
        }
        fun gap() { y += 6f }
    }

    private fun drawCameraRail(c: Canvas, link: Boolean) {
        val rail = Rail(0f, video.left)
        rail.begin(c, video.top + CAMERA_RAIL)
        rail.caption(c, "CAMERA")
        val (photo, record) = rail.pair()
        if (railButton(c, photo, "photo_camera", "Photo", enabled = link)) send(Cmd.PHOTO)
        val recording = on(Hud.RECORDING)
        if (railButton(c, record, if (recording) "stop" else "videocam", if (recording) "Stop" else "Record",
                active = recording, enabled = link, tint = DANGER)) {
            send(Cmd.RECORD_TOGGLE)
        }
        rail.gap()
        rail.caption(c, "VIEW")
        val view = s[Hud.VIEW_SOURCE].toInt()
        val (eo, ir) = rail.pair()
        if (railButton(c, eo, "visibility", "EO", active = view == 1, enabled = link)) send(Cmd.SET_VIEW, 1f)
        if (railButton(c, ir, "device_thermostat", "IR", active = view == 2, enabled = link)) send(Cmd.SET_VIEW, 2f)
        val (eoIr, irEo) = rail.pair()
        if (railButton(c, eoIr, "layers", "EO + IR", active = view == 0, enabled = link)) send(Cmd.SET_VIEW, 0f)
        if (railButton(c, irEo, "layers", "IR + EO", active = view == 3, enabled = link)) send(Cmd.SET_VIEW, 3f)
        rail.gap()
        rail.caption(c, "ZOOM")
        val (minus, plus) = rail.pair()
        val zoomOut = holdButton(c, minus, "zoom_out", link)
        val zoomIn = holdButton(c, plus, "zoom_in", link)
        val zoom = if (zoomIn) 1 else if (zoomOut) -1 else 0
        if (zoom != heldZoom) {
            heldZoom = zoom
            send(Cmd.ZOOM, zoom.toFloat())
        }
        val level = rail.row(36f)
        text.textSize = 28f
        text.color = if (s[Hud.ZOOM] > 25.05f) WARNING else TEXT // digital zoom in amber, as the slider marks it
        text.textAlign = Paint.Align.CENTER
        c.drawText(if (s[Hud.ZOOM] > 0f) String.format(Locale.US, "%.1f×", s[Hud.ZOOM]) else "—", level.centerX(), level.centerY() + 10f, text)
        text.textAlign = Paint.Align.LEFT
        if (railButton(c, rail.row(), "center_focus_strong", "Autofocus", enabled = link)) send(Cmd.AUTOFOCUS)
    }

    private fun drawGimbalRail(c: Canvas, link: Boolean) {
        val rail = Rail(video.right, width)
        val manager = s[Hud.GIMBAL_PROTOCOL].toInt() == 2
        // Most used first: the gimbal's mode and centre, then head tracking (its comfort
        // settings are in the VR sheet: set once, not in flight), then the tracker.
        rail.begin(c, video.top + 10f + 26f * 3 + (BUTTON + 8f) * 4 + 6f * 2 + 12f + (if (manager) 64f + 8f else 0f))
        rail.caption(c, "GIMBAL")
        val mode = s[Hud.GIMBAL_MODE].toInt()
        val (lock, follow) = rail.pair()
        if (railButton(c, lock, "lock", "Lock", active = mode == 1, enabled = link)) send(Cmd.GIMBAL_MODE, 1f)
        if (railButton(c, follow, "navigation", "Follow", active = mode == 2, enabled = link)) send(Cmd.GIMBAL_MODE, 2f)
        val (mapping, center) = rail.pair()
        if (railButton(c, mapping, "map", "Mapping", active = mode == 3, enabled = link)) send(Cmd.GIMBAL_MODE, 3f)
        if (railButton(c, center, "filter_center_focus", "Center", enabled = link)) send(Cmd.GIMBAL_MODE, 4f)
        if (manager) {
            // Who drives the gimbal through the autopilot, as on the tablets: press to take
            // control, or to give it back.
            val ours = s[Hud.GIMBAL_CONTROL].toInt() == 1
            val holder = when (s[Hud.GIMBAL_CONTROL].toInt()) {
                1 -> "press to release"
                2 -> "held by ${s[Hud.CONTROL_SYSTEM].toInt()}/${s[Hud.CONTROL_COMPONENT].toInt()}"
                3 -> "nobody in control"
                else -> "no gimbal manager heard"
            }
            val r = rail.row(64f)
            val took = control(c, r, RADIUS, "control", ours, link, null) {
                label.typeface = grotesk700
                label.color = if (link) TEXT else TEXT_OFF
                fitLabel(if (ours) "IN CONTROL" else "TAKE CONTROL", r.width() - 16f, 19f)
                c.drawText(if (ours) "IN CONTROL" else "TAKE CONTROL", r.centerX(), r.centerY() - 2f, label)
                body.textSize = 15f
                body.color = if (ours) TEXT else TEXT_DIM
                body.textAlign = Paint.Align.CENTER
                c.drawText(holder, r.centerX(), r.centerY() + 20f, body)
                body.textAlign = Paint.Align.LEFT
            }
            if (took) send(Cmd.TAKE_CONTROL, if (ours) 0f else 1f)
        }
        rail.gap()
        rail.caption(c, "HEAD TRACKING")
        val headOn = s[Hud.HEAD_MODE] >= 0.5f
        val (head, recentre) = rail.pair()
        if (railButton(c, head, "view_in_ar", if (headOn) "Head on" else "Head off", active = headOn, enabled = link)) send(Cmd.HEAD_TOGGLE)
        if (railButton(c, recentre, "my_location", "Recentre", enabled = link && headOn)) send(Cmd.HEAD_RECENTRE)
        rail.gap()
        rail.caption(c, "TRACKING")
        val tracking = s[Hud.TRACKING_STATE].toInt() != 0 || s[Hud.TRACKING_MODE].toInt() == 1
        val (stop, ai) = rail.pair()
        if (railButton(c, stop, "cancel", if (s[Hud.TRACKING_STATE].toInt() == 2) "Lost · stop" else "Stop",
                enabled = link && tracking, active = s[Hud.TRACKING_STATE].toInt() == 1, tint = DANGER)) {
            send(Cmd.TRACK_STOP)
        }
        // The payload reports no state for this and its acknowledgement seldom comes back
        // (flight 2026-11-13), so the button shows what was asked, and a second press within
        // a second is taken as the same press, not as "off again".
        val aiOn = on(Hud.AI_ON)
        aiButton.set(ai)
        if (railButton(c, ai, "auto_awesome", "AI", active = aiOn, enabled = link)) {
            val nowMs = SystemClock.elapsedRealtime()
            if (!animated || nowMs - lastAiMs > AI_REPRESS_MS) {
                lastAiMs = nowMs
                send(Cmd.TRACKER_FUNCTION, if (aiOn) 0f else 1f)
            }
        }
    }

    /**
     * The camera against the aircraft, seen from above, as the other apps draw it: the
     * aircraft points up, the cone is where the camera looks (as wide as its field of view),
     * the ring is a compass when the aircraft's heading is known, and the arc on the right is
     * the pitch from 30° up to straight down. Under the camera rail, outside the picture, and
     * never faded with the rails: it is read at a glance, not pointed at.
     */
    private fun drawAttitude(c: Canvas) {
        val box = RectF(8f, video.top + CAMERA_RAIL + 8f, video.left - 8f, height - 90f)
        val radius = minOf(64f, (box.height() - 57f) / 2, (box.width() - 30f) / 2)
        if (radius < 36f) return // a very wide picture leaves no room under the rail
        panel(c, box, 22f)
        val cx = box.centerX() - 8f
        val cy = box.top + 10f + radius
        val valid = on(Hud.GIMBAL_VALID)
        val yaw = if (valid && on(Hud.YAW_VALID)) s[Hud.YAW] else null
        val yawNorth = if (valid && on(Hud.YAW_NORTH_VALID)) s[Hud.YAW_NORTH] else null
        val heading = if (on(Hud.HEADING_VALID)) s[Hud.HEADING] else null
        fun at(r: Float, degrees: Float): Pair<Float, Float> { // clockwise from straight up
            val a = Math.toRadians(degrees.toDouble())
            return cx + r * Math.sin(a).toFloat() to cy - r * Math.cos(a).toFloat()
        }

        // Heading up when the camera's direction against the nose is known, North up when only
        // its bearing is (the aircraft's orientation is then unknown and it is not drawn).
        val showAircraft = yaw != null || yawNorth == null
        val rotation = if (showAircraft) heading ?: 0f else 0f
        val compass = if (showAircraft) heading != null else true
        val coneAngle = yaw ?: yawNorth

        fill.color = Color.argb(140, 0x0A, 0x0B, 0x10)
        c.drawCircle(cx, cy, radius, fill)
        stroke.color = STROKE
        stroke.strokeWidth = 1.5f
        c.drawCircle(cx, cy, radius, stroke)
        for (bearing in 0 until 360 step 10) {
            if (compass && bearing % 90 == 0) continue // letters instead
            val major = bearing % 30 == 0
            val (x0, y0) = at(radius - 2f, bearing - rotation)
            val (x1, y1) = at(radius - if (major) 9f else 5f, bearing - rotation)
            stroke.color = if (major) TEXT_DIM else TEXT_OFF
            stroke.strokeWidth = if (major) 2f else 1.5f
            c.drawLine(x0, y0, x1, y1, stroke)
        }
        if (compass) {
            label.typeface = grotesk700
            label.textSize = maxOf(13f, radius * 0.22f)
            for ((bearing, letter) in COMPASS) {
                val (x, y) = at(radius - label.textSize * 0.8f, bearing - rotation)
                label.color = if (bearing == 0) MAGENTA else TEXT_DIM
                c.drawText(letter, x, y + label.textSize * 0.36f, label)
            }
        }
        if (coneAngle != null) {
            val half = ((if (s[Hud.HFOV] > 0f) s[Hud.HFOV] else 30f) / 2).coerceIn(3f, 40f)
            val length = radius * 0.86f
            clip.rewind()
            clip.moveTo(cx, cy)
            clip.arcTo(RectF(cx - length, cy - length, cx + length, cy + length), coneAngle - half - 90f, half * 2)
            clip.close()
            fill.shader = RadialGradient(cx, cy, length, Color.argb(153, 0xEE, 0x49, 0xA7), Color.argb(31, 0xC2, 0x18, 0x8F), Shader.TileMode.CLAMP)
            c.drawPath(clip, fill)
            fill.shader = null
            stroke.color = MAGENTA
            stroke.strokeWidth = 1.5f
            c.drawPath(clip, stroke)
            val (x, y) = at(radius - 3f, coneAngle)
            stroke.strokeWidth = 3f
            stroke.strokeCap = Paint.Cap.ROUND
            c.drawLine(cx, cy, x, y, stroke)
            stroke.strokeCap = Paint.Cap.BUTT
        }
        if (showAircraft) {
            val size = radius * 0.42f
            clip.rewind()
            val outline = AIRCRAFT + AIRCRAFT.reversed().drop(1).dropLast(1).map { -it.first to it.second }
            outline.forEachIndexed { k, p ->
                if (k == 0) clip.moveTo(cx + p.first * size, cy - p.second * size) else clip.lineTo(cx + p.first * size, cy - p.second * size)
            }
            clip.close()
            fill.color = Color.argb(if (valid) 235 else 90, 0xF5, 0xF6, 0xF8)
            c.drawPath(clip, fill)
            stroke.color = Color.argb(180, 0x0A, 0x0B, 0x10)
            stroke.strokeWidth = 1.5f
            c.drawPath(clip, stroke)
        }
        // Lubber line: the aircraft's nose (or North) on the ring.
        clip.rewind()
        clip.moveTo(cx, cy - radius + 8f)
        clip.lineTo(cx - 5f, cy - radius - 1f)
        clip.lineTo(cx + 5f, cy - radius - 1f)
        clip.close()
        fill.color = TEXT
        c.drawPath(clip, fill)

        // Pitch: θ (up positive) sits θ above the 3 o'clock direction, like a side view.
        val arcRadius = radius + 9f
        val arc = RectF(cx - arcRadius, cy - arcRadius, cx + arcRadius, cy + arcRadius)
        stroke.strokeCap = Paint.Cap.ROUND
        stroke.strokeWidth = 4f
        stroke.color = Color.argb(46, 255, 255, 255)
        c.drawArc(arc, -PITCH_TOP, PITCH_TOP - PITCH_BOTTOM, false, stroke)
        stroke.strokeCap = Paint.Cap.BUTT
        stroke.strokeWidth = 2f
        stroke.color = TEXT_DIM
        for (degrees in PITCH_TICKS) {
            val a = Math.toRadians(degrees.toDouble())
            val r0 = arcRadius + 3f
            val r1 = arcRadius + if (degrees == 0f) 8f else 6f
            c.drawLine(cx + r0 * Math.cos(a).toFloat(), cy - r0 * Math.sin(a).toFloat(),
                cx + r1 * Math.cos(a).toFloat(), cy - r1 * Math.sin(a).toFloat(), stroke)
        }
        if (valid) {
            val value = s[Hud.PITCH].coerceIn(PITCH_BOTTOM, PITCH_TOP)
            stroke.strokeCap = Paint.Cap.ROUND
            stroke.strokeWidth = 4f
            stroke.color = MAGENTA
            if (value != 0f) c.drawArc(arc, -maxOf(value, 0f), Math.abs(value), false, stroke)
            stroke.strokeCap = Paint.Cap.BUTT
            val a = Math.toRadians(value.toDouble())
            val mx = cx + arcRadius * Math.cos(a).toFloat()
            val my = cy - arcRadius * Math.sin(a).toFloat()
            fill.color = MAGENTA
            c.drawCircle(mx, my, 6f, fill)
            stroke.color = TEXT
            stroke.strokeWidth = 2f
            c.drawCircle(mx, my, 6f, stroke)
        }
        stroke.strokeWidth = 2f

        // Figures: the pan runs to ±320°, so the operator sees the gimbal winding to its stop.
        val pan = if (valid && on(Hud.PAN_VALID)) s[Hud.PAN] else yaw
        val line = buildString {
            append("P ").append(if (valid) signed(s[Hud.PITCH]) else "—")
            append("   Y ").append(pan?.let(::signed) ?: "—")
            if (yawNorth != null) append(String.format(Locale.US, "   %03d°", Math.round(yawNorth) % 360))
        }
        label.typeface = grotesk600
        label.color = if (on(Hud.PAN_NEAR_LIMIT)) WARNING else TEXT
        fitLabel(line, box.width() - 16f, 19f)
        c.drawText(line, box.centerX(), box.bottom - 11f, label)
    }

    private fun signed(value: Float): String {
        val degrees = Math.round(value)
        return if (degrees == 0) "0°" else String.format(Locale.US, "%+d°", degrees)
    }

    /**
     * The screen's handles, as the headset's own windows have them: a corner at each bottom
     * end resizes it, the bar beside the right one moves it (and the right stick pushes it
     * away or pulls it in). Held with the trigger; letting go drops it.
     */
    private fun drawHandles(c: Canvas) {
        val grab = s[Hud.GRAB].toInt()
        if (grabbing != 0 && !triggerDown) {
            grabbing = 0
            send(Cmd.GRAB, 0f)
        }
        val size = 76f
        val corners = listOf(
            RectF(6f, height - size - 6f, 6f + size, height - 6f) to true,
            RectF(width - size - 6f, height - size - 6f, width - 6f, height - 6f) to false,
        )
        for ((r, left) in corners) {
            val lit = hover(r) || grab == 2
            stroke.color = if (lit) TEXT else TEXT_DIM
            stroke.strokeWidth = if (lit) 8f else 6f
            stroke.strokeCap = Paint.Cap.ROUND
            val x = if (left) r.left + 10f else r.right - 10f
            val inner = if (left) r.right - 14f else r.left + 14f
            val y = r.bottom - 10f
            c.drawLine(x, y, inner, y, stroke)
            c.drawLine(x, y, x, r.top + 14f, stroke)
            stroke.strokeCap = Paint.Cap.BUTT
            stroke.strokeWidth = 2f
            if (pressed(r, true)) {
                grabbing = 2
                send(Cmd.GRAB, 2f)
            }
        }
        val bar = RectF(width - size - 6f - 132f, height - 58f, width - size - 6f - 12f, height - 10f)
        val lit = hover(bar) || grab == 1
        surface(c, bar, 24f, grab == 1, if (lit) 1f else 0f)
        icon.color = TEXT
        icon.textSize = 32f
        c.drawText("open_with", bar.centerX(), bar.centerY() + 16f, icon)
        if (pressed(bar, true)) {
            grabbing = 1
            send(Cmd.GRAB, 1f)
        }
    }

    private fun drawBottomBar(c: Canvas, link: Boolean) {
        val mid1 = video.bottom + 34f
        val inverted = s[Hud.HEAD_INVERTED].toInt()
        val signs = if (inverted != 0) " [${if (inverted and 1 != 0) "P" else ""}${if (inverted and 2 != 0) "Y" else ""} reversed]" else ""
        val fault = s[Hud.HEAD_FAULT].toInt()
        val head = when {
            s[Hud.HEAD_MODE] < 0.5f -> "Head tracking off"
            fault == 1 -> "Head tracking stopped · the gimbal did not move · recentre to retry"
            fault == 2 -> "Head tracking stopped · the gimbal moved away · recentre to retry"
            fault == 3 -> "Head tracking by angles needs Gimbal v2 or the gimbal manager"
            on(Hud.HEAD_HELD) -> "Head tracking · held by the tracker"
            on(Hud.HEAD_CLUTCHED) -> "Head tracking · hold the left grip to move the camera"
            !on(Hud.HEAD_POSE_FRESH) -> "Head tracking · no pose"
            on(Hud.HEAD_FOLLOWING) -> String.format(Locale.US, "Head tracking · following (%.1f°)%s%s", s[Hud.HEAD_ERROR], signs,
                if (s[Hud.HEAD_SCALE] < 0.995f) String.format(Locale.US, " · ×%.2f", s[Hud.HEAD_SCALE]) else "")
            else -> "Head tracking · waiting for the gimbal"
        }
        // A view-only seat has no head tracking to report.
        var x = if (viewOnly) video.left
                else chip(c, video.left, mid1, head, "view_in_ar", if (fault != 0) DANGER else if (s[Hud.HEAD_MODE] >= 0.5f) MAGENTA else TEXT_DIM)
        val detections = s[Hud.DETECTION_COUNT].toInt()
        if (detections > 0) x = chip(c, x, mid1, "$detections", "auto_awesome", OK)
        // Following the head with nothing of the room in view is the hardest on the stomach.
        val darkWhileTracking = s[Hud.HEAD_MODE] >= 0.5f && on(Hud.PASSTHROUGH_ACTIVE) && s[Hud.ROOM_DIM] > 0.97f
        if (darkWhileTracking) {
            chip(c, x, mid1, "Room dark: more motion sickness", "brightness_2", WARNING)
            if (!darkWarned) notice("Head tracking in the dark is harder on the stomach: keep the room visible (VR button)")
        }
        darkWarned = darkWhileTracking
        drawAircraft(c, mid1)

        // Thermal bar while the IR picture is in view; the controls legend otherwise.
        val view = s[Hud.VIEW_SOURCE].toInt()
        val rowTop = video.bottom + 62f
        val rowBottom = height - 6f
        if (link && viewOnly && (view == 2 || view == 3 || view == 0) && rowBottom - rowTop > 30f) {
            drawThermalState(c, RectF(video.left, rowTop, video.left + 600f, rowBottom))
        } else if (link && (view == 2 || view == 3 || view == 0) && rowBottom - rowTop > 30f) {
            val palette = s[Hud.IR_PALETTE].toInt()
            val type = s[Hud.IR_CAMERA_TYPE].toInt()
            // Palette, IR zoom and the isotherm: what the thermal picture needs in flight. No
            // FFC: the camera corrects itself (the tablets left it out too).
            val bar = RectF(video.left, rowTop, video.left + 860f, rowBottom)
            panel(c, bar, 18f)
            val inner = RectF(bar.left + 6f, bar.top + 5f, bar.right - 6f, bar.bottom - 5f)
            icon.color = TEXT_DIM
            icon.textSize = 28f
            c.drawText("palette", inner.left + 24f, inner.centerY() + 14f, icon)
            val prev = RectF(inner.left + 50f, inner.top, inner.left + 104f, inner.bottom)
            val next = RectF(inner.left + 330f, inner.top, inner.left + 384f, inner.bottom)
            if (button(c, prev, "‹", enabled = palette >= 0)) send(Cmd.PALETTE, ((palette - 1 + PALETTES) % PALETTES).toFloat())
            text.textAlign = Paint.Align.CENTER
            text.color = TEXT
            text.textSize = 22f
            c.drawText(if (palette >= 0) backend.paletteName(type, palette) else "—", (prev.right + next.left) / 2, inner.centerY() + 8f, text)
            if (button(c, next, "›", enabled = palette >= 0)) send(Cmd.PALETTE, ((palette + 1) % PALETTES).toFloat())
            // IR zoom 1x..8x (C_T_ZOOM index = level - 1).
            val irLevel = Math.round(s[Hud.IR_ZOOM]) // NaN-safe: 0, unknown
            val known = irLevel >= 1
            val out = RectF(inner.left + 396f, inner.top, inner.left + 450f, inner.bottom)
            val inn = RectF(inner.left + 520f, inner.top, inner.left + 574f, inner.bottom)
            if (button(c, out, "−", enabled = known && irLevel > 1)) send(Cmd.IR_ZOOM, (irLevel - 2).toFloat())
            c.drawText(if (known) "$irLevel×" else "—", (out.right + inn.left) / 2, inner.centerY() + 8f, text)
            if (button(c, inn, "+", enabled = known && irLevel < 8)) send(Cmd.IR_ZOOM, irLevel.toFloat())
            text.textAlign = Paint.Align.LEFT
            // The isotherm (the payload's web settings page): always here, so it is never
            // looked for. A press switches it; the button beside opens presets and the value.
            // Until the page has answered it is grey and opens the sheet, which says why.
            val isoValid = on(Hud.ISO_VALID)
            val isoOn = isoValid && on(Hud.ISO_ON)
            isoButton.set(inner.left + 586f, inner.top, inner.right - 64f, inner.bottom)
            isoMoreButton.set(inner.right - 56f, inner.top, inner.right, inner.bottom)
            val isoTitle = when {
                isoOn -> "ISO ${s[Hud.ISO_THRESHOLD_C].toInt()} °C"
                isoValid -> "ISO off"
                else -> "ISO"
            }
            if (button(c, isoButton, isoTitle, active = isoOn, color = if (isoValid) TEXT else TEXT_OFF)) {
                if (isoValid) send(Cmd.ISOTHERM, if (isoOn) 0f else 1f) else sheet = Sheet.ISOTHERM
            }
            if (button(c, isoMoreButton, "°C", active = sheet == Sheet.ISOTHERM)) toggle(Sheet.ISOTHERM)
        } else {
            isoButton.setEmpty()
            isoMoreButton.setEmpty()
            body.textSize = 18f
            body.color = TEXT_OFF
            c.drawText(if (viewOnly) VIEW_ONLY_LEGEND else LEGEND, video.left, height - 16f, body)
        }
    }

    /**
     * The thermal bar of a view-only seat: what the IR picture is set to (palette, IR zoom,
     * the isotherm), with nothing to press, as the tablets grey their bar.
     */
    private fun drawThermalState(c: Canvas, bar: RectF) {
        isoButton.setEmpty()
        isoMoreButton.setEmpty()
        panel(c, bar, 18f)
        val mid = bar.centerY()
        val palette = s[Hud.IR_PALETTE].toInt()
        icon.color = TEXT_DIM
        icon.textSize = 28f
        c.drawText("palette", bar.left + 30f, mid + 14f, icon)
        text.textAlign = Paint.Align.CENTER
        text.textSize = 22f
        text.color = TEXT
        c.drawText(if (palette >= 0) backend.paletteName(s[Hud.IR_CAMERA_TYPE].toInt(), palette) else "—", bar.left + 180f, mid + 8f, text)
        val irLevel = Math.round(s[Hud.IR_ZOOM]) // NaN-safe: 0, unknown
        c.drawText(if (irLevel >= 1) "IR $irLevel×" else "IR —", bar.left + 360f, mid + 8f, text)
        val isoValid = on(Hud.ISO_VALID)
        val isoOn = isoValid && on(Hud.ISO_ON)
        text.color = if (isoOn) MAGENTA else if (isoValid) TEXT_DIM else TEXT_OFF
        c.drawText(when {
            isoOn -> "ISO ${s[Hud.ISO_THRESHOLD_C].toInt()} °C"
            isoValid -> "ISO off"
            else -> "ISO —"
        }, bar.left + 510f, mid + 8f, text)
        text.textAlign = Paint.Align.LEFT
    }

    /**
     * The Herelink's radio link, as the core reads its RADIO_STATUS: RSSI and SNR, amber when
     * weak, red when critical or lost. Nothing before the first one is heard.
     */
    private fun radioChipText(): Triple<String, String, Int>? {
        val level = s[Hud.RADIO_LEVEL].toInt()
        if (level == RADIO_UNKNOWN) return null
        val color = when (level) {
            RADIO_WEAK -> WARNING
            RADIO_CRITICAL, RADIO_LOST -> DANGER
            else -> TEXT
        }
        return if (on(Hud.RADIO_VALID)) {
            Triple(String.format(Locale.US, "%d dBm  SNR %d", s[Hud.RADIO_RSSI_DBM].toInt(), s[Hud.RADIO_SNR_DB].toInt()),
                "settings_input_antenna", color)
        } else {
            Triple("No radio", "signal_cellular_off", color)
        }
    }

    /**
     * The aircraft's own figures, when the autopilot shares the link: one pill at the right
     * end of the bottom bar (the top bar is the link and the camera, the bottom one the head
     * and the aircraft). Altitude above home, ground and air speed, battery.
     */
    private fun drawAircraft(c: Canvas, mid: Float) {
        val items = ArrayList<Triple<String, String, Int>>() // caption, figure, colour
        if (on(Hud.VEHICLE_ALTITUDE_VALID)) items += Triple("ALT", String.format(Locale.US, "%.0f m", s[Hud.VEHICLE_ALTITUDE]), TEXT)
        if (on(Hud.VEHICLE_SPEED_VALID)) {
            items += Triple("GS", String.format(Locale.US, "%.0f m/s", s[Hud.VEHICLE_GROUNDSPEED]), TEXT)
            if (s[Hud.VEHICLE_AIRSPEED] > 0.5f) items += Triple("AS", String.format(Locale.US, "%.0f m/s", s[Hud.VEHICLE_AIRSPEED]), TEXT)
        }
        if (on(Hud.VEHICLE_BATTERY_VALID)) {
            val percent = s[Hud.VEHICLE_BATTERY_PERCENT].toInt()
            val figure = String.format(Locale.US, "%.1f V", s[Hud.VEHICLE_BATTERY_V]) + if (percent >= 0) "  $percent %" else ""
            items += Triple("BAT", figure, if (percent in 0 until BATTERY_LOW) DANGER else if (percent in 0 until BATTERY_WARN) WARNING else TEXT)
        }
        if (items.isEmpty()) return
        text.textSize = 22f
        caption.textSize = 15f
        caption.color = TEXT_OFF
        val gap = 22f
        var inner = 34f // the icon
        for ((title, figure, _) in items) inner += gap + caption.measureText(title) + 8f + text.measureText(figure)
        val r = RectF(video.right - inner - 36f, mid - 22f, video.right, mid + 22f)
        fill.shader = LinearGradient(0f, r.top, 0f, r.bottom, PANEL_TOP, PANEL_BOTTOM, Shader.TileMode.CLAMP)
        c.drawRoundRect(r, 22f, 22f, fill)
        fill.shader = null
        stroke.color = STROKE
        stroke.strokeWidth = 1.5f
        c.drawRoundRect(r, 22f, 22f, stroke)
        stroke.strokeWidth = 2f
        icon.color = TEXT_DIM
        icon.textSize = 26f
        c.drawText("flight", r.left + 18f + 13f, mid + 13f, icon)
        var x = r.left + 18f + 34f
        for ((title, figure, color) in items) {
            x += gap
            c.drawText(title, x, mid + 6f, caption)
            x += caption.measureText(title) + 8f
            text.color = color
            c.drawText(figure, x, mid + 8f, text)
            x += text.measureText(figure)
        }
    }

    /**
     * A slider held with the trigger: the pointer drags the thumb while it is down, wherever
     * it wanders. Returns the new fraction while it is dragged, null otherwise.
     */
    private fun slider(c: Canvas, r: RectF, key: String, fraction: Float): Float? {
        val hit = RectF(r.left - 18f, r.centerY() - 28f, r.right + 18f, r.centerY() + 28f)
        if (pressed(hit, true)) activeSlider = key
        if (activeSlider == key && !triggerDown) activeSlider = null
        val dragged = activeSlider == key && pointerX >= 0f
        val f = if (dragged) ((pointerX - r.left) / r.width()).coerceIn(0f, 1f) else fraction.coerceIn(0f, 1f)
        val lit = dragged || hover(hit)
        val mid = r.centerY()
        fill.color = Color.argb(150, 0x2A, 0x2C, 0x3A)
        c.drawRoundRect(RectF(r.left, mid - 6f, r.right, mid + 6f), 6f, 6f, fill)
        val x = r.left + f * r.width()
        if (x > r.left + 1f) {
            fill.shader = LinearGradient(r.left, 0f, r.right, 0f, intArrayOf(MAGENTA, FUCHSIA, PURPLE), null, Shader.TileMode.CLAMP)
            c.drawRoundRect(RectF(r.left, mid - 6f, x, mid + 6f), 6f, 6f, fill)
            fill.shader = null
        }
        fill.color = TEXT
        c.drawCircle(x, mid, if (dragged) 20f else if (lit) 18f else 15f, fill)
        if (lit) {
            stroke.color = MAGENTA
            stroke.strokeWidth = 3f
            c.drawCircle(x, mid, if (dragged) 20f else 18f, stroke)
            stroke.strokeWidth = 2f
        }
        return if (dragged) f else null
    }

    /**
     * The right stick's speeds and feel, as the other apps' settings have them, with sliders:
     * top speed, how much slower with zoom, the curve, and up to which speed slow moves aim by
     * angles. They act at once; letting a slider go writes the profile.
     */
    private fun drawControls(c: Canvas) {
        val w = 820f
        val h = 96f + 4 * 96f + 60f + 22f
        val r = RectF(video.centerX() - w / 2, video.centerY() - h / 2, video.centerX() + w / 2, video.centerY() + h / 2)
        fill.color = Color.argb(245, 10, 11, 16)
        c.drawRoundRect(r, 26f, 26f, fill)
        stroke.color = STROKE
        c.drawRoundRect(r, 26f, 26f, stroke)
        label.typeface = grotesk700
        label.textSize = 28f
        label.color = TEXT
        c.drawText("Controls", r.centerX(), r.top + 46f, label)
        body.textSize = 17f
        body.color = TEXT_DIM
        body.textAlign = Paint.Align.CENTER
        c.drawText("Right stick · hold the trigger on a slider and drag · saved to the profile", r.centerX(), r.top + 74f, body)
        body.textAlign = Paint.Align.LEFT

        val zoom = maxOf(1f, s[Hud.ZOOM])
        var y = r.top + 96f
        var saved = false
        fun row(key: String, title: String, which: Int, index: Int, min: Float, max: Float, step: Float,
                figure: (Float) -> String, note: (Float) -> String) {
            val held = activeSlider == key
            val current = if (held) sliderValue[key] ?: s[index] else s[index]
            caption.textSize = 15f
            caption.color = TEXT_OFF
            c.drawText(title, r.left + 24f, y + 18f, caption)
            val track = RectF(r.left + 34f, y + 30f, r.right - 190f, y + 78f)
            val dragged = slider(c, track, key, (current - min) / (max - min))
            var value = current
            if (dragged != null) {
                value = Math.round((min + dragged * (max - min)) / step) * step
                if (value != sliderValue[key]) {
                    sliderValue[key] = value
                    send(Cmd.CONTROL, which.toFloat(), value)
                }
            } else if (held) {
                saved = true // let go this frame
            }
            text.textAlign = Paint.Align.RIGHT
            text.color = TEXT
            text.textSize = 26f
            c.drawText(figure(value), r.right - 24f, y + 62f, text)
            text.textAlign = Paint.Align.LEFT
            body.textSize = 15f
            body.color = TEXT_DIM
            body.textAlign = Paint.Align.RIGHT
            c.drawText(note(value), r.right - 24f, y + 18f, body)
            body.textAlign = Paint.Align.LEFT
            y += 96f
        }
        val wasActive = activeSlider
        row("speed", "TOP SPEED", 0, Hud.CTL_MAX_SPEED, 10f, 120f, 1f,
            { String.format(Locale.US, "%.0f °/s", it) }, { "full stick at 1×" })
        row("zoom", "SLOWER WITH ZOOM", 1, Hud.CTL_ZOOM_COMP, 0f, 1f, 0.05f,
            { "${Math.round(it * 100)} %" },
            { String.format(Locale.US, "now %.1f °/s at %.1f×", s[Hud.CTL_MAX_SPEED] * Math.pow(zoom.toDouble(), -it.toDouble()), zoom) })
        row("expo", "CURVE", 2, Hud.CTL_EXPO, 0f, 1f, 0.05f,
            { "${Math.round(it * 100)} %" }, { "0 linear · 100 finest around the centre" })
        row("fine", "FINE AIM BELOW", 3, Hud.CTL_FINE_AIM, 0f, 10f, 0.5f,
            { if (it < 0.25f) "off" else String.format(Locale.US, "%.1f °/s", it) },
            { "slower moves aim by angles · the gimbal ignores rates under 2 °/s" })
        // What each button does, on a card over each controller while it is looked at.
        var labels = on(Hud.CONTROLLER_LABELS)
        if (button(c, RectF(r.left + 24f, y, r.left + 324f, y + 52f), "Labels on the controllers", active = labels)) {
            labels = !labels
            send(Cmd.CONTROL, 4f, if (labels) 1f else 0f)
            saved = true
        }
        if (saved || (wasActive != null && activeSlider == null)) {
            fun now(key: String, index: Int) = sliderValue[key] ?: s[index]
            onControls(s[Hud.PROFILE_INDEX].toInt(),
                StickSettings(now("speed", Hud.CTL_MAX_SPEED), now("zoom", Hud.CTL_ZOOM_COMP), now("expo", Hud.CTL_EXPO), now("fine", Hud.CTL_FINE_AIM), labels))
        }
        if (activeSlider == null) sliderValue.clear()
        if (button(c, RectF(r.right - 204f, y, r.right - 24f, y + 52f), "Close")) sheet = Sheet.NONE
        // Presses inside the sheet never reach the picture.
        val p = click
        if (p != null && r.contains(p[0], p[1])) click = null
    }

    private fun drawConnections(c: Canvas, connected: Boolean) {
        val rows = profileNames.size
        val w = 820f
        val h = 96f + rows * 66f + 8f + (28f + 60f) * 2 + 8f + 60f + 22f
        val r = RectF(video.centerX() - w / 2, video.centerY() - h / 2, video.centerX() + w / 2, video.centerY() + h / 2)
        fill.color = Color.argb(245, 10, 11, 16)
        c.drawRoundRect(r, 26f, 26f, fill)
        stroke.color = STROKE
        c.drawRoundRect(r, 26f, 26f, stroke)
        label.typeface = grotesk700
        label.textSize = 28f
        label.color = TEXT
        c.drawText("Connections", r.centerX(), r.top + 46f, label)
        body.textSize = 17f
        body.color = TEXT_DIM
        body.textAlign = Paint.Align.CENTER
        c.drawText("Edit profiles on the 2D panel: close (✕) in the top bar", r.centerX(), r.top + 74f, body)
        body.textAlign = Paint.Align.LEFT
        var y = r.top + 96f
        val active = s[Hud.PROFILE_INDEX].toInt()
        for (k in 0 until rows) {
            val row = RectF(r.left + 24f, y, r.right - 24f, y + 58f)
            if (button(c, row, profileNames[k], active = connected && k == active)) {
                send(Cmd.CONNECT, k.toFloat())
                sheet = Sheet.NONE
            }
            y += 66f
        }
        y += 8f

        // How gimbal commands travel, changed while connected (for this session; the panel
        // keeps the profile's own).
        caption.textSize = 15f
        caption.color = TEXT_OFF
        c.drawText("GIMBAL COMMANDS", r.left + 24f, y + 18f, caption)
        y += 28f
        segments(c, y, r.left + 24f, r.right - 24f, listOf("Gimbal v2 (direct)", "Mount control", "Gimbal manager"),
            s[Hud.GIMBAL_PROTOCOL].toInt()) { send(Cmd.GIMBAL_PROTOCOL, it.toFloat()) }
        y += 60f

        // Head tracking: by angles (what the Orus L follows) or by rates, and the rate loop's gain.
        c.drawText("HEAD TRACKING", r.left + 24f, y + 18f, caption)
        val angle = s[Hud.HEAD_MODE_SETTING].toInt() != 1
        // Beside the mode: by angles, how much the head's motion shrinks with the zoom; by
        // rates, the loop's gain.
        c.drawText(if (angle) "SCALING WITH ZOOM" else "RATE GAIN  ·  °/s PER DEGREE", r.left + 24f + 380f, y + 18f, caption)
        y += 28f
        segments(c, y, r.left + 24f, r.left + 24f + 340f, listOf("Angle", "Rate"), if (angle) 0 else 1) {
            send(Cmd.HEAD_MODE, if (it == 0) 2f else 1f)
        }
        val gx = r.left + 24f + 380f
        val gain = s[Hud.HEAD_GAIN]
        val comp = s[Hud.HEAD_ZOOM_COMP]
        if (button(c, RectF(gx, y, gx + 80f, y + 52f), "−")) {
            if (angle) send(Cmd.HEAD_ZOOM_COMP, (comp - 0.1f).coerceAtLeast(0f)) else send(Cmd.HEAD_GAIN, (gain - 0.1f).coerceAtLeast(0.1f))
        }
        text.textAlign = Paint.Align.CENTER
        text.color = TEXT
        text.textSize = 26f
        c.drawText(if (angle) "${Math.round(comp * 100)} %" else String.format(Locale.US, "%.1f", gain), gx + 135f, y + 36f, text)
        text.textAlign = Paint.Align.LEFT
        if (button(c, RectF(gx + 190f, y, gx + 270f, y + 52f), "+")) {
            if (angle) send(Cmd.HEAD_ZOOM_COMP, (comp + 0.1f).coerceAtMost(1f)) else send(Cmd.HEAD_GAIN, (gain + 0.1f).coerceAtMost(20f))
        }
        if (angle && s[Hud.HEAD_SCALE] < 0.995f) {
            body.textSize = 16f
            body.color = TEXT_DIM
            c.drawText(String.format(Locale.US, "now ×%.2f", s[Hud.HEAD_SCALE]), gx + 284f, y + 34f, body)
        }
        y += 60f

        // How much the log keeps (the LOG button of the top bar records it).
        val detailed = on(Hud.LOG_DETAILED)
        if (button(c, RectF(r.left + 24f, y, r.left + 224f, y + 52f), "Detailed log", active = detailed)) {
            send(Cmd.LOG_DETAIL, if (detailed) 0f else 1f)
        }
        if (button(c, RectF(r.right - 404f, y, r.right - 214f, y + 52f), "Disconnect", enabled = connected, color = DANGER)) {
            send(Cmd.DISCONNECT)
            sheet = Sheet.NONE
        }
        if (button(c, RectF(r.right - 204f, y, r.right - 24f, y + 52f), "Close")) sheet = Sheet.NONE
        // Presses inside the sheet never reach the picture.
        val p = click
        if (p != null && r.contains(p[0], p[1])) click = null
    }

    /**
     * A row of text buttons with one lit: the choices of a setting. `onPick` gets the one
     * pressed; `rects`, when given, where each was drawn (for tests).
     */
    private fun segments(c: Canvas, top: Float, left: Float, right: Float, titles: List<String>, selected: Int,
                         enabled: Boolean = true, rects: MutableList<RectF>? = null, onPick: (Int) -> Unit) {
        val gap = 8f
        val each = (right - left - gap * (titles.size - 1)) / titles.size
        titles.forEachIndexed { k, title ->
            val x = left + k * (each + gap)
            val r = RectF(x, top, x + each, top + 52f)
            rects?.add(r)
            if (button(c, r, title, active = k == selected, enabled = enabled)) onPick(k)
        }
    }

    /** "1920 × 1080" for each resolution level of a camera's stream, from the core. */
    private fun streamSizeTitles(camera: Int): List<String> {
        streamSizes[camera]?.let { return it }
        val flat = backend.streamResolutions(camera)
        val titles = List(flat.size / 2) { "${flat[2 * it]} × ${flat[2 * it + 1]}" }
        if (titles.isNotEmpty()) streamSizes[camera] = titles // an empty answer is asked again
        return titles
    }

    /**
     * The payload's own settings that have no place on the rails: how often the laser range
     * finder measures, and the encoder of the stream the Orus L serves itself (bitrate and
     * picture size, per camera), which is what plays when the video comes straight from it.
     * Each press goes to the payload at once. It reports no stream setting back, so the lit
     * choice there is what was asked in this session.
     */
    private fun drawCamera(c: Canvas, link: Boolean) {
        val w = 820f // as the other sheets: clear of the map in the picture's corner
        val h = 96f + (28f + 60f) * 4 + 34f + 60f + 22f
        val r = RectF(video.centerX() - w / 2, video.centerY() - h / 2, video.centerX() + w / 2, video.centerY() + h / 2)
        fill.color = Color.argb(245, 10, 11, 16)
        c.drawRoundRect(r, 26f, 26f, fill)
        stroke.color = STROKE
        c.drawRoundRect(r, 26f, 26f, stroke)
        label.typeface = grotesk700
        label.textSize = 28f
        label.color = TEXT
        c.drawText("Payload", r.centerX(), r.top + 46f, label)
        body.textSize = 17f
        body.color = TEXT_DIM
        body.textAlign = Paint.Align.CENTER
        c.drawText(if (link) "Sent to the payload at once" else "No link to the payload", r.centerX(), r.top + 74f, body)
        body.textAlign = Paint.Align.LEFT
        val left = r.left + 24f
        val right = r.right - 24f
        var y = r.top + 96f
        caption.textSize = 15f
        caption.color = TEXT_OFF

        c.drawText("LASER RANGE FINDER  ·  MEASUREMENTS PER SECOND", left, y + 18f, caption)
        y += 28f
        lrfButtons.clear()
        segments(c, y, left, right, LRF_MODES, s[Hud.LRF_MODE].toInt(), link, lrfButtons) { send(Cmd.LRF_MODE, it.toFloat()) }
        y += 60f

        // The stream: one encoder per camera.
        c.drawText("THE ORUS L'S OWN STREAM  ·  CAMERA", left, y + 18f, caption)
        y += 28f
        streamCameraButtons.clear()
        segments(c, y, left, left + 340f, listOf("EO", "IR"), if (streamCamera == STREAM_EO) 0 else 1, rects = streamCameraButtons) {
            streamCamera = if (it == 0) STREAM_EO else STREAM_IR
        }
        val eo = streamCamera == STREAM_EO
        y += 60f

        val askedKbps = s[if (eo) Hud.STREAM_KBPS_EO else Hud.STREAM_KBPS_IR]
        val measured = if (on(Hud.VIDEO_ACTIVE)) String.format(Locale.US, "  ·  NOW %.1f Mb/s ARRIVING", s[Hud.BITRATE_KBPS] / 1000f) else ""
        c.drawText("BITRATE$measured", left, y + 18f, caption)
        y += 28f
        bitrateButtons.clear()
        segments(c, y, left, right, STREAM_MBPS.map { "$it Mb/s" }, STREAM_MBPS.indexOfFirst { it * 1000f == askedKbps },
            link, bitrateButtons) { send(Cmd.STREAM_BITRATE, streamCamera.toFloat(), STREAM_MBPS[it] * 1000f) }
        y += 60f

        c.drawText("PICTURE SIZE", left, y + 18f, caption)
        y += 28f
        resolutionButtons.clear()
        segments(c, y, left, right, streamSizeTitles(streamCamera), s[if (eo) Hud.STREAM_LEVEL_EO else Hud.STREAM_LEVEL_IR].toInt(),
            link, resolutionButtons) { send(Cmd.STREAM_RESOLUTION, streamCamera.toFloat(), it.toFloat()) }
        y += 60f

        body.textSize = 16f
        body.color = TEXT_DIM
        c.drawText("For video from the Orus L itself, not a Herelink's. Lit: asked in this session.",
            left, y + 18f, body)
        y += 34f
        if (button(c, RectF(r.right - 204f, y, r.right - 24f, y + 52f), "Close")) sheet = Sheet.NONE
        // Presses inside the sheet never reach the picture.
        val p = click
        if (p != null && r.contains(p[0], p[1])) click = null
    }

    /** A sheet's frame, title and subtitle; returns its rectangle. */
    private fun sheetFrame(c: Canvas, h: Float, title: String, subtitle: String, subtitleColor: Int = TEXT_DIM): RectF {
        val w = 820f // as the other sheets: clear of the map in the picture's corner
        val r = RectF(video.centerX() - w / 2, video.centerY() - h / 2, video.centerX() + w / 2, video.centerY() + h / 2)
        fill.color = Color.argb(245, 10, 11, 16)
        c.drawRoundRect(r, 26f, 26f, fill)
        stroke.color = STROKE
        c.drawRoundRect(r, 26f, 26f, stroke)
        label.typeface = grotesk700
        label.textSize = 28f
        label.color = TEXT
        c.drawText(title, r.centerX(), r.top + 46f, label)
        body.textSize = 17f
        body.color = subtitleColor
        body.textAlign = Paint.Align.CENTER
        c.drawText(subtitle, r.centerX(), r.top + 74f, body)
        body.textAlign = Paint.Align.LEFT
        caption.textSize = 15f
        caption.color = TEXT_OFF
        return r
    }

    /** Presses inside a sheet never reach the picture. */
    private fun keepClicks(r: RectF) {
        val p = click
        if (p != null && r.contains(p[0], p[1])) click = null
    }

    /**
     * The payload's own isotherm (its web settings page: one threshold, everything warmer is
     * coloured): on or off, a preset, or a value of one's own, sent with Apply. Over 150 °C
     * the core saves the high measurement range with it. Until the page has answered, the
     * sheet says why nothing can be set.
     */
    private fun drawIsotherm(c: Canvas, link: Boolean) {
        val valid = on(Hud.ISO_VALID)
        val isoOn = valid && on(Hud.ISO_ON)
        val threshold = s[Hud.ISO_THRESHOLD_C].toInt()
        val subtitle = when {
            valid -> "The payload's own isotherm  ·  everything warmer than the threshold is coloured"
            on(Hud.WEB_FAILED) -> "The payload's web page does not answer (the profile's address, port 8000)"
            link -> "Reading the payload's web page…"
            else -> "No link to the payload"
        }
        val r = sheetFrame(c, 96f + (28f + 60f) * 3 + 34f + 60f + 22f, "Isotherm", subtitle,
            if (on(Hud.WEB_FAILED) && !valid) WARNING else TEXT_DIM)
        val left = r.left + 24f
        val right = r.right - 24f
        var y = r.top + 96f

        c.drawText("ISOTHERM", left, y + 18f, caption)
        y += 28f
        isoOnOff.clear()
        segments(c, y, left, left + 340f, listOf("Off", "On"), if (!valid) -1 else if (isoOn) 1 else 0, valid, isoOnOff) {
            send(Cmd.ISOTHERM, it.toFloat())
        }
        y += 60f

        c.drawText("PRESETS  ·  SENT AT ONCE", left, y + 18f, caption)
        y += 28f
        isoPresets.clear()
        segments(c, y, left, right, ISO_PRESET_NAMES, if (isoOn) ISO_PRESETS.indexOf(threshold) else -1, valid, isoPresets) {
            isoDraft = ISO_PRESETS[it]
            send(Cmd.ISOTHERM, 2f, ISO_PRESETS[it].toFloat())
        }
        y += 60f

        // A value of one's own: steps of 1 and 10, then Apply (switches it on too).
        val draft = (isoDraft ?: threshold).coerceIn(0, ISO_MAX_C)
        val range = if (draft > ISO_LOW_RANGE_MAX_C || s[Hud.ISO_RANGE].toInt() == 1) "−20 to 550 °C" else "−20 to 150 °C"
        c.drawText("THRESHOLD  ·  MEASURES $range", left, y + 18f, caption)
        y += 28f
        isoSteps.clear()
        val steps = intArrayOf(-10, -1, 1, 10)
        val titles = listOf("−10", "−1", "+1", "+10")
        for (k in 0 until 4) {
            val x = if (k < 2) left + k * 96f else left + 330f + (k - 2) * 96f
            val b = RectF(x, y, x + 88f, y + 52f)
            isoSteps.add(b)
            if (button(c, b, titles[k], enabled = valid)) isoDraft = (draft + steps[k]).coerceIn(0, ISO_MAX_C)
        }
        text.textSize = 30f
        text.color = if (valid) TEXT else TEXT_OFF
        text.textAlign = Paint.Align.CENTER
        c.drawText(if (valid) "$draft °C" else "— °C", left + 192f + (330f - 192f) / 2, y + 37f, text)
        text.textAlign = Paint.Align.LEFT
        isoApply.set(left + 540f, y, right, y + 52f)
        if (button(c, isoApply, if (valid) "Apply $draft °C" else "Apply", active = valid && isoOn && draft == threshold, enabled = valid)) {
            send(Cmd.ISOTHERM, 2f, draft.toFloat())
        }
        y += 60f

        body.textSize = 16f
        body.color = TEXT_DIM
        c.drawText("Saved on the payload's web page; it shows in the picture at once.", left, y + 18f, body)
        y += 34f
        if (button(c, RectF(r.right - 204f, y, r.right - 24f, y + 52f), "Close")) sheet = Sheet.NONE
        keepClicks(r)
    }

    /**
     * What makes the headset comfortable, set before a flight rather than in it: the room
     * around the screen, where the screen goes with head tracking on, bringing it in front,
     * and the clutch and vignette of head tracking. Saved to the profile.
     */
    private fun drawVr(c: Canvas) {
        val r = sheetFrame(c, 96f + (28f + 60f) * 3 + 34f + 60f + 22f, "VR", "The room, the screen and head-tracking comfort  ·  saved to the profile")
        val left = r.left + 24f
        val right = r.right - 24f
        var y = r.top + 96f

        c.drawText("ROOM AROUND THE SCREEN", left, y + 18f, caption)
        if (on(Hud.PASSTHROUGH_ACTIVE)) c.drawText("DIMMING", left + 500f, y + 18f, caption)
        y += 28f
        roomButtons.clear()
        if (on(Hud.PASSTHROUGH_ACTIVE)) {
            // As it is, dimmed (how much: − / +), or dark.
            segments(c, y, left, left + 460f, listOf("Clear", "Dimmed", "Dark"), roomState(), rects = roomButtons) { setRoom(it) }
            val dx = left + 500f
            if (button(c, RectF(dx, y, dx + 80f, y + 52f), "−")) {
                dimLevel = (dimLevel - 0.05f).coerceAtLeast(0.05f)
                send(Cmd.ROOM_DIM, dimLevel)
            }
            text.textAlign = Paint.Align.CENTER
            text.color = TEXT
            text.textSize = 26f
            c.drawText("${(dimLevel * 100).toInt()} %", dx + 135f, y + 36f, text)
            text.textAlign = Paint.Align.LEFT
            if (button(c, RectF(dx + 190f, y, dx + 270f, y + 52f), "+")) {
                dimLevel = (dimLevel + 0.05f).coerceAtMost(0.95f)
                send(Cmd.ROOM_DIM, dimLevel)
            }
        } else {
            body.textSize = 18f
            body.color = TEXT_DIM
            c.drawText("Passthrough is off in this profile, or the headset does not offer it.", left, y + 34f, body)
        }
        y += 60f

        c.drawText("SCREEN WITH HEAD TRACKING ON", left, y + 18f, caption)
        y += 28f
        vrToggles.clear()
        val follows = on(Hud.FOLLOW_HEAD)
        segments(c, y, left, left + 520f, listOf("Follows the head", "Stays in the room"), if (follows) 0 else 1, rects = vrToggles) {
            send(Cmd.FOLLOW_HEAD, if (it == 0) 1f else 0f)
        }
        if (button(c, RectF(left + 540f, y, right, y + 52f), "Bring in front")) send(Cmd.PLACE_PANEL)
        y += 60f

        c.drawText("HEAD-TRACKING COMFORT", left, y + 18f, caption)
        y += 28f
        // Clutch: the camera moves with the head only while the left grip is held. Vignette:
        // the picture's edge darkens in fast head turns.
        val clutch = RectF(left, y, left + 256f, y + 52f)
        val vignette = RectF(left + 264f, y, left + 520f, y + 52f)
        vrToggles.add(clutch)
        vrToggles.add(vignette)
        if (button(c, clutch, "Clutch", active = on(Hud.CLUTCH))) send(Cmd.CLUTCH, if (on(Hud.CLUTCH)) 0f else 1f)
        if (button(c, vignette, "Vignette", active = on(Hud.VIGNETTE))) send(Cmd.VIGNETTE, if (on(Hud.VIGNETTE)) 0f else 1f)
        y += 60f

        body.textSize = 16f
        body.color = TEXT_DIM
        c.drawText("Dimming: how dark \"Dimmed\" is. The screen's size and distance are set on the 2D panel.", left, y + 18f, body)
        y += 34f
        if (button(c, RectF(r.right - 204f, y, r.right - 24f, y + 52f), "Close")) sheet = Sheet.NONE
        keepClicks(r)
    }

    /** Command ids: `Command` in hud_layout.h. */
    private object Cmd {
        const val TRACK_AT = 1
        const val SET_VIEW = 2
        const val PHOTO = 3
        const val RECORD_TOGGLE = 4
        const val ZOOM = 5
        const val AUTOFOCUS = 6
        const val HEAD_TOGGLE = 7
        const val HEAD_RECENTRE = 8
        const val GIMBAL_MODE = 9
        const val TRACK_STOP = 10
        const val TRACKER_FUNCTION = 11
        const val PALETTE = 12
        const val CONNECT = 14
        const val DISCONNECT = 15
        const val HEAD_GAIN = 16
        const val PLACE_PANEL = 17
        const val GIMBAL_PROTOCOL = 18
        const val TAKE_CONTROL = 19
        const val HEAD_MODE = 20
        const val ROOM_DIM = 21
        const val FOLLOW_HEAD = 22
        const val HEAD_ZOOM_COMP = 23
        const val CLUTCH = 24
        const val VIGNETTE = 25
        const val GRAB = 26
        const val PICTURE_ONLY = 27
        const val LOG = 28
        const val LOG_DETAIL = 29
        const val CONTROL = 30
        const val ISOTHERM = 31
        const val LRF_MODE = 32
        const val STREAM_BITRATE = 33
        const val STREAM_RESOLUTION = 34
        const val IR_ZOOM = 35
    }

    companion object {
        /** Canvas height for a picture of this aspect (the width is fixed). */
        fun canvasHeight(aspect: Float): Int {
            val videoWidth = WIDTH / (1 + 2 * Hud.MARGIN_SIDE)
            return (videoWidth / aspect * (1 + Hud.MARGIN_TOP + Hud.MARGIN_BOTTOM)).toInt()
        }

        const val WIDTH = 1920
        const val PERIOD_MS = 33L
        const val NOTICE_MS = 4000L
        const val PALETTES = 10
        /** The range finder's rates, in the order of the camera's LRF_MODE setting. */
        val LRF_MODES = listOf("1 Hz", "4 Hz", "10 Hz", "Off")
        /** Cameras of the payload's own stream (imago_stream_camera). */
        const val STREAM_EO = 1
        const val STREAM_IR = 2
        /** Stream bitrates offered, Mb/s (the other apps' list; the payload takes 0.512 to 16). */
        val STREAM_MBPS = listOf(1, 2, 3, 4, 6, 8)
        const val RADIUS = 24f  // 13 dp on the tablet
        const val BUTTON = 92f  // rail button height
        /** The camera rail's height: three captions, five rows, the zoom figure, two gaps. */
        const val CAMERA_RAIL = 10f + 26f * 3 + (BUTTON + 8f) * 5 + 44f + 6f * 2 + 12f
        /** The aircraft's battery turns amber under this percentage, red under the other. */
        const val AI_REPRESS_MS = 1000L
        const val MAP_SIZE = 300f   // the map's side in the picture's corner
        const val TILE_DRAW = 170f  // a 256 px tile is drawn this large (the buffer is 2x denser)
        const val MAP_ALPHA = 205   // translucent until pointed at
        const val BATTERY_WARN = 30
        const val BATTERY_LOW = 15
        /** The web isotherm's threshold limit, and the low measurement range's top (imago_core.h). */
        const val ISO_MAX_C = 550
        const val ISO_LOW_RANGE_MAX_C = 150
        /** imago_radio_level (imago_core.h). */
        const val RADIO_UNKNOWN = 0
        const val RADIO_WEAK = 2
        const val RADIO_CRITICAL = 3
        const val RADIO_LOST = 4
        const val PITCH_TOP = 30f
        const val PITCH_BOTTOM = -90f
        val PITCH_TICKS = floatArrayOf(0f, -45f, -90f)
        val COMPASS = listOf(0 to "N", 90 to "E", 180 to "S", 270 to "W")
        /** Fixed-wing / VTOL silhouette seen from above, nose up. Right half; x is mirrored. */
        val AIRCRAFT = listOf(
            0f to 1f, 0.07f to 0.86f, 0.08f to 0.32f, 1f to 0.07f, 1f to -0.07f, 0.08f to 0.02f,
            0.06f to -0.6f, 0.4f to -0.76f, 0.4f to -0.86f, 0.05f to -0.84f, 0f to -0.92f,
        )
        const val LEGEND = "Trigger: press a button, or track on the picture  ·  sticks: gimbal / zoom  ·  A head  ·  B stop track  ·  grip point  ·  X photo  ·  Y record"
        /** A view-only seat: what still works, and why the rest does not. */
        const val VIEW_ONLY_LEGEND = "View only: nothing is sent to the payload  ·  menu: clear view  ·  right stick click: screen in front"
        const val VIEW_ONLY_CHIP = "VIEW ONLY"

        // The apps' palette (Theme.kt on Android).
        val SURFACE = Color.rgb(0x0A, 0x0B, 0x10)
        val RAISED = Color.rgb(0x14, 0x15, 0x1C)
        val RAISED_HOVER = Color.rgb(0x2A, 0x2C, 0x38)
        val OUTLINE = Color.rgb(0x3A, 0x3C, 0x48)
        val TEXT = Color.rgb(0xF5, 0xF6, 0xF8)
        val TEXT_DIM = Color.argb(158, 0xF5, 0xF6, 0xF8) // text at 62 %
        val TEXT_OFF = Color.argb(97, 0xF5, 0xF6, 0xF8)  // text at 38 %
        val MAGENTA = Color.rgb(0xEE, 0x49, 0xA7)
        val FUCHSIA = Color.rgb(0xC2, 0x18, 0x8F)
        val PURPLE = Color.rgb(0x7E, 0x2D, 0x91)
        // Glass: the surfaces at about half strength, a little lighter at the top.
        val PANEL_TOP = Color.argb(140, 0x1A, 0x1C, 0x26)
        val PANEL_BOTTOM = Color.argb(120, 0x0A, 0x0B, 0x10)
        val GLASS_TOP = Color.argb(150, 0x2A, 0x2C, 0x3A)
        val GLASS_BOTTOM = Color.argb(130, 0x14, 0x15, 0x1C)
        /** The picture's corner radius as a fraction of its width (kPictureCorner in gl_renderer.cpp). */
        const val PICTURE_CORNER = 0.018f
        /** The buffer is this many times denser than the layout. */
        const val BUFFER_SCALE = 2f
        const val RAILS_STAY_MS = 4000L
        const val RAILS_RESTING_ALPHA = 0.4f
        /** The Isotherm sheet's presets, deg C: warm ground, people, hot, fire. */
        val ISO_PRESETS = intArrayOf(20, 35, 100, 150)
        val ISO_PRESET_NAMES = listOf("20 °C", "35 °C · People", "100 °C · Hot", "150 °C · Fire")
        val STROKE = Color.argb(26, 255, 255, 255)      // white at 10 %
        val DANGER = Color.rgb(0xEF, 0x44, 0x44)
        val OK = Color.rgb(0x34, 0xD3, 0x99)
        val WARNING = Color.rgb(0xFB, 0xBF, 0x24)
    }
}
