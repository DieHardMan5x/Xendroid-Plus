package xendroid.compose.ui.controllertest

import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.input.InputManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.InputDevice
import android.view.InputEvent
import android.view.KeyEvent
import android.view.MotionEvent
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.clickable
import androidx.compose.runtime.saveable.rememberSaveable
import xendroid.compose.ui.design.XdSkin
import xendroid.compose.ui.keymap.FittedPad
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Icon
import androidx.compose.material3.Text
import androidx.compose.material3.minimumInteractiveComponentSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin
import kotlinx.coroutines.launch
import xendroid.compose.R
import xendroid.compose.gamepad.ButtonGlyphStyle
import xendroid.compose.gamepad.ButtonGlyphs
import xendroid.compose.gamepad.ControlOptions
import xendroid.compose.gamepad.ControlOptionsStore
import xendroid.compose.gamepad.ControllerTestModel
import xendroid.compose.gamepad.ControllerUse
import xendroid.compose.gamepad.GamepadCapture
import xendroid.compose.gamepad.RumbleIntensity
import xendroid.compose.gamepad.SonyPadLayout
import xendroid.compose.gamepad.StickCircularity
import xendroid.compose.gamepad.StickRange
import xendroid.compose.gamepad.TestedDevice
import xendroid.compose.gamepad.usesSystemRumbleFallback
import xendroid.compose.settings.Setting
import xendroid.compose.settings.SettingsSchema
import xendroid.compose.settings.SettingsViewModel
import xendroid.compose.gamepad.PadMotors
import xendroid.compose.gamepad.rumbleAmplitude
import xendroid.compose.ui.controls.InputDevices
import xendroid.compose.ui.controls.PadRumbleState
import xendroid.compose.ui.controls.rememberPadRumble
import xendroid.compose.ui.design.BadgeTone
import xendroid.compose.ui.design.LocalButtonGlyphStyle
import xendroid.compose.ui.design.LocalSwapConfirm
import xendroid.compose.ui.design.NoteTone
import xendroid.compose.ui.design.Xd
import xendroid.compose.ui.design.XdArea
import xendroid.compose.ui.design.XdBadge
import xendroid.compose.ui.design.XdButton
import xendroid.compose.ui.design.XdButtonKind
import xendroid.compose.ui.design.XdButtonSize
import xendroid.compose.ui.design.XdCard
import xendroid.compose.ui.design.XdHint
import xendroid.compose.ui.design.XdIcons
import xendroid.compose.ui.design.XdNote
import xendroid.compose.ui.design.XdSegmented
import xendroid.compose.ui.design.XdSingleScreen
import xendroid.compose.ui.design.XdStepper
import xendroid.compose.ui.design.XdText
import xendroid.compose.ui.rumbleLabel
import xendroid.compose.ui.settings.GlobalSettingsEditing
import xendroid.compose.ui.settings.stepped
import xendroid.compose.ui.settings.valueLabel
import xendroid.compose.ui.design.statePlate
import xendroid.compose.ui.design.xdRound

/** How long B must be held to leave with a controller only. */
private const val HOLD_TO_LEAVE_MS = 1000L

/** The host's own cut on every stick axis (the core's dead zone comes on top). */
private const val APP_DEADZONE = 0.08f

/**
 * U05: every connected controller, live: the drawn controller lights what is pressed and the
 * checklist marks what already worked, the sticks show the dead zone and what the game gets
 * (the core's dead zone can be changed right there), triggers have bars, a gyroscope its
 * reading, and vibration plays only when asked. Inputs here go to no game and no other screen.
 * [model] and [listen] let the screenshots feed the test themselves.
 */
@Composable
fun ControllerTestScreen(
    onBack: () -> Unit,
    global: SettingsViewModel? = null,
    model: ControllerTestModel = remember { ControllerTestModel() },
    listen: Boolean = true,
    onKeymap: (() -> Unit)? = null,
    circularity: CircularityStore = remember { CircularityStore() },
    motorsOf: ((TestedDevice) -> Int)? = null,
) {
    val context = LocalContext.current
    // The same choice as the in-game menu's "button icons".
    var glyphChoice by remember { mutableStateOf(ButtonGlyphs.read(context)) }
    var devices by remember { mutableStateOf(model.all) }
    var events by remember { mutableStateOf(model.events) }
    val gyro = remember { mutableStateMapOf<Int, FloatArray>() }
    val rumble = rememberPadRumble()
    val optionsStore = remember { ControlOptionsStore(context.applicationContext) }
    val options by optionsStore.options.collectAsStateWithLifecycle(initialValue = ControlOptions())
    val scope = rememberCoroutineScope()
    fun publish() { devices = model.all; events = model.events }

    if (listen) DisposableEffect(Unit) {
        val input = context.getSystemService(Context.INPUT_SERVICE) as InputManager
        val handler = Handler(Looper.getMainLooper())
        val gyroListeners = HashMap<Int, Pair<android.hardware.SensorManager, SensorEventListener>>()
        fun add(id: Int) {
            val device = InputDevice.getDevice(id)?.takeIf(xendroid.compose.ui.design.Gamepads::isController) ?: return
            model.connected(InputDevices.describe(context, device))
            if (Build.VERSION.SDK_INT >= 31 && id !in gyroListeners) {
                val sensors = device.sensorManager
                sensors.getDefaultSensor(Sensor.TYPE_GYROSCOPE)?.let { sensor ->
                    val listener = object : SensorEventListener {
                        override fun onSensorChanged(event: SensorEvent) { gyro[id] = event.values.copyOf(3) }
                        override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
                    }
                    if (sensors.registerListener(listener, sensor, android.hardware.SensorManager.SENSOR_DELAY_UI)) {
                        gyroListeners[id] = sensors to listener
                    }
                }
            }
            publish()
        }
        val listener = object : InputManager.InputDeviceListener {
            override fun onInputDeviceAdded(deviceId: Int) = add(deviceId)
            override fun onInputDeviceChanged(deviceId: Int) = add(deviceId)
            override fun onInputDeviceRemoved(deviceId: Int) {
                gyroListeners.remove(deviceId)?.let { (sensors, l) -> sensors.unregisterListener(l) }
                gyro.remove(deviceId)
                model.disconnected(deviceId)
                publish()
            }
        }
        input.registerInputDeviceListener(listener, handler)
        input.inputDeviceIds.forEach(::add)
        GamepadCapture.listener = { event -> handle(event, model, onBack, circularity).also { if (it) publish() } }
        onDispose {
            GamepadCapture.listener = null
            input.unregisterInputDeviceListener(listener)
            gyroListeners.values.forEach { (sensors, l) -> sensors.unregisterListener(l) }
        }
    }
    BackHandler(onBack = onBack)

    // The core's dead zones are changed here too: a durable write when leaving, read again on return.
    val owner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    if (global != null) DisposableEffect(owner, global) {
        val observer = androidx.lifecycle.LifecycleEventObserver { _, e ->
            when (e) {
                androidx.lifecycle.Lifecycle.Event.ON_PAUSE -> global.flush()
                androidx.lifecycle.Lifecycle.Event.ON_RESUME -> global.onResume()
                else -> {}
            }
        }
        owner.lifecycle.addObserver(observer)
        onDispose { owner.lifecycle.removeObserver(observer); global.flush() }
    }
    val values = global?.values?.collectAsStateWithLifecycle()?.value
    val editing = remember(global, values) { if (global != null && values != null) GlobalSettingsEditing(global, values) else null }
    val connected = devices.count { it.connected }
    val swap = LocalSwapConfirm.current
    // In the Xbox 360 Experience the pad is drawn on the white left side and everything it reads
    // on the grey right side, so the whole pad is seen without scrolling; elsewhere, one card.
    val split = XdSkin.x360
    var pickedId by rememberSaveable { mutableStateOf<Int?>(null) }
    val shown = devices.firstOrNull { it.id == pickedId } ?: devices.firstOrNull { it.connected } ?: devices.firstOrNull()
    val sideContent: @Composable ColumnScope.() -> Unit = {
        if (split && shown != null) FittedPad { m -> TestPad(shown, glyphChoice, m) }
        else XdNote(stringResource(R.string.ct_intro), tone = NoteTone.INFO, icon = XdIcons.info)
    }
    XdSingleScreen(
        title = stringResource(R.string.lib_menu_test_controllers),
        area = XdArea.CONTROLS,
        subtitle = if (connected > 0) pluralStringResource(R.plurals.xd_ct_count, connected, connected) else null,
        onBack = onBack,
        headIcon = XdIcons.gamepad,
        actions = {
            if (onKeymap != null) {
                XdButton(
                    stringResource(R.string.xd_pad_keymap),
                    onKeymap,
                    kind = XdButtonKind.GHOST,
                    size = XdButtonSize.SM,
                    icon = XdIcons.keyboard,
                )
            }
        },
        hints = listOf(XdHint(if (swap) "A" else "B", stringResource(R.string.xd_ct_hold_b), onBack)),
        side = sideContent,
        sideWeight = 0.46f,
        sideTile = false,
        sideFits = true,
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            if (devices.isEmpty()) XdCard(Modifier.fillMaxWidth()) { Text(stringResource(R.string.ct_none), style = XdText.body, color = Xd.colors.fg) }
            val slots = ControllerTestModel.playerSlots(devices, ControllerUse.descriptors)
            if (split && devices.size > 1) DevicePicker(devices, shown?.id) { pickedId = it }
            (if (split) listOfNotNull(shown) else devices).forEach { device ->
                DeviceCard(
                    device = device,
                    slot = slots[device.id],
                    gyro = gyro[device.id],
                    rumble = rumble,
                    options = options,
                    editing = editing,
                    withPad = !split,
                    glyphChoice = glyphChoice,
                    onGlyphChoice = { ButtonGlyphs.write(context, it); glyphChoice = it },
                    circularity = circularity,
                    motorsOf = motorsOf,
                    onBorrow = { pad ->
                        // A pad the app could not tell is built in: the player says it rumbles through the device's motor.
                        PadMotors.setBorrowed(context, pad.descriptor, true)
                        InputDevice.getDevice(pad.id)?.let { model.connected(InputDevices.describe(context, it)); publish() }
                    },
                    onOuterDeadzoneChange = { leftStick, next ->
                        scope.launch {
                            optionsStore.update {
                                if (leftStick) it.copy(leftStickOuterDeadzone = next)
                                else it.copy(rightStickOuterDeadzone = next)
                            }
                        }
                    },
                )
            }
            if (split && shown != null) XdNote(stringResource(R.string.ct_intro), tone = NoteTone.INFO, icon = XdIcons.info)
            if (events.isNotEmpty()) XdCard(Modifier.fillMaxWidth(), title = stringResource(R.string.ct_connections), icon = XdIcons.timeline) {
                events.take(10).forEach { Text(eventText(it), style = XdText.bodySm, color = Xd.colors.fg2) }
            }
        }
    }
}

/** True when the event belonged to a controller (it is then the test's alone). */
private fun handle(event: InputEvent, model: ControllerTestModel, onBack: () -> Unit, circularity: CircularityStore): Boolean {
    val controller = event.source and InputDevice.SOURCE_GAMEPAD == InputDevice.SOURCE_GAMEPAD ||
        event.source and InputDevice.SOURCE_JOYSTICK == InputDevice.SOURCE_JOYSTICK
    if (!controller) return false   // the phone's own Back and touch keep working
    when (event) {
        is KeyEvent -> {
            // What the game gets: a Sony pad on the generic layout is corrected there, so it is here too (#281).
            val key = SonyPadLayout.remapKeyEvent(event)
            if (key.action == KeyEvent.ACTION_DOWN && key.keyCode == KeyEvent.KEYCODE_BUTTON_B &&
                key.eventTime - key.downTime >= HOLD_TO_LEAVE_MS) {
                onBack()
                return true
            }
            if (key.repeatCount == 0) model.key(key.deviceId, key.keyCode, key.action == KeyEvent.ACTION_DOWN)
        }
        is MotionEvent -> if (event.action == MotionEvent.ACTION_MOVE) {
            val axes = SonyPadLayout.readPadAxes(event)
            circularity.add(event.deviceId, axes)
            model.motion(event.deviceId, axes)
        }
    }
    return true
}

/** The core's dead zone of one stick (0..0.3), with the host's own cut as its floor. */
private fun deadZone(editing: GlobalSettingsEditing?, s: Setting?): Float =
    maxOf(APP_DEADZONE, s?.let { editing?.raw(it)?.toFloatOrNull() } ?: 0f)

private fun gets(v: Float, dz: Float, outer: Float = 0f) = StickRange.scaleAxis(v, dz, outer)

private fun n2(v: Float): String = "%.2f".format(v)

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun DeviceCard(
    device: TestedDevice,
    slot: Int?,
    gyro: FloatArray?,
    rumble: PadRumbleState,
    options: ControlOptions,
    editing: GlobalSettingsEditing?,
    onOuterDeadzoneChange: (Boolean, Float) -> Unit,
    glyphChoice: ButtonGlyphStyle,
    onGlyphChoice: (ButtonGlyphStyle) -> Unit,
    circularity: CircularityStore,
    motorsOf: ((TestedDevice) -> Int)?,
    withPad: Boolean = true,
    onBorrow: (TestedDevice) -> Unit = {},
) {
    val context = LocalContext.current
    val glyphStyle = glyphFor(glyphChoice, device.vendor, device.product, LocalButtonGlyphStyle.current)
    val hasHandheldMotor = remember { PadMotors.handheld(context) != null }
    val default = options.rumble
    val c = Xd.colors
    val left = SettingsSchema.byKey["HID|left_stick_deadzone_percentage"]
    val right = SettingsSchema.byKey["HID|right_stick_deadzone_percentage"]
    val dzLeft = deadZone(editing, left)
    val dzRight = deadZone(editing, right)
    XdCard(Modifier.fillMaxWidth()) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            Column(Modifier.weight(1f)) {
                Text(device.name + if (device.connected) "" else " · " + stringResource(R.string.ct_disconnected), style = XdText.label, color = c.fg,
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text("%04X:%04X · %s".format(device.vendor, device.product, device.sources.joinToString(", ")), style = XdText.mono.copy(fontSize = 11.sp), color = c.fg3)
            }
            if (device.connected) XdBadge(slot?.let { stringResource(R.string.ct_plays_as, it + 1) }
                ?: stringResource(if (device.descriptor in ControllerUse.descriptors) R.string.ct_no_slot else R.string.ct_plays_on_press),
                tone = if (slot != null) BadgeTone.ACCENT else BadgeTone.WARN)
        }
        // The controller's family, and the glyphs every screen and the game's menu use.
        val familyName = stringResource(glyphName(ButtonGlyphs.detectFromVendorProduct(device.vendor, device.product)))
        Text(stringResource(R.string.ct_family, familyName), style = XdText.bodySm, color = c.fg2)
        FlowRow(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(stringResource(R.string.ct_glyphs), style = XdText.bodySm, color = c.fg2, modifier = Modifier.align(Alignment.CenterVertically))
            val choices = glyphChoices(glyphChoice).map { it to stringResource(glyphName(it)) }
            XdSegmented(choices, glyphChoice, onGlyphChoice, compact = true)
        }
        BoxWithConstraints {
            val wide = withPad && maxWidth >= 640.dp
            val drawing: @Composable () -> Unit = {
                Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                    if (withPad) TestPad(device, glyphChoice, Modifier.widthIn(max = 320.dp))
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        ControllerTestModel.CHECKLIST.forEach { button ->
                            CheckChip(ButtonGlyphs.mapLabel(button, glyphStyle), button in device.pressed, button in device.seen)
                        }
                    }
                }
            }
            val readings: @Composable () -> Unit = {
                val resets = circularity.version   // a reset redraws the sticks
                val (leftTurn, rightTurn) = circularity.of(device.id)
                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    Row(horizontalArrangement = Arrangement.spacedBy(14.dp), verticalAlignment = Alignment.CenterVertically) {
                        Stick(device.axes.lx, device.axes.ly, dzLeft, options.leftStickOuterDeadzone, stringResource(R.string.xd_ct_left), leftTurn, resets)
                        Stick(device.axes.rx, device.axes.ry, dzRight, options.rightStickOuterDeadzone, stringResource(R.string.xd_ct_right), rightTurn, resets)
                        Column(Modifier.weight(1f)) {
                            val leftShort = stringResource(R.string.xd_ct_left_short)
                            val rightShort = stringResource(R.string.xd_ct_right_short)
                            Text(stringResource(R.string.xd_ct_game_gets), style = XdText.small, color = c.fg3)
                            Text("$leftShort ${n2(gets(device.axes.lx, dzLeft, options.leftStickOuterDeadzone))}; ${n2(gets(device.axes.ly, dzLeft, options.leftStickOuterDeadzone))}", style = XdText.mono.copy(fontSize = 12.sp), color = c.fg)
                            Text("$rightShort ${n2(gets(device.axes.rx, dzRight, options.rightStickOuterDeadzone))}; ${n2(gets(device.axes.ry, dzRight, options.rightStickOuterDeadzone))}", style = XdText.mono.copy(fontSize = 12.sp), color = c.fg)
                        }
                    }
                    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        // Values, not the stick's own object: that one is the same after a turn, and the row would be skipped.
                        Roundness(stringResource(R.string.xd_ct_left), leftTurn.coverage, leftTurn.error())
                        Roundness(stringResource(R.string.xd_ct_right), rightTurn.coverage, rightTurn.error())
                        XdButton(stringResource(R.string.ct_round_reset), { circularity.reset(device.id) }, Modifier.heightIn(min = 48.dp),
                            kind = XdButtonKind.GHOST, size = XdButtonSize.SM, icon = XdIcons.reset)
                    }
                    Trigger(ButtonGlyphs.mapLabel("LT", glyphStyle), device.axes.lt)
                    Trigger(ButtonGlyphs.mapLabel("RT", glyphStyle), device.axes.rt)
                    if (editing != null && left != null && right != null) {
                        Column(Modifier.fillMaxWidth().clip(xdRound(12.dp)).background(c.s2).padding(horizontal = 12.dp, vertical = 10.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            Text(stringResource(R.string.xd_ct_dz_core), style = XdText.labelSm, color = c.fg)
                            DeadZoneRow(stringResource(R.string.xd_ct_left), left, editing)
                            DeadZoneRow(stringResource(R.string.xd_ct_right), right, editing)
                        }
                    }
                    Column(Modifier.fillMaxWidth().clip(xdRound(12.dp)).background(c.s2).padding(horizontal = 12.dp, vertical = 10.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(stringResource(R.string.xd_ct_outer_dz), style = XdText.labelSm, color = c.fg)
                        OuterDeadZoneRow(stringResource(R.string.xd_ct_left), options.leftStickOuterDeadzone) {
                            onOuterDeadzoneChange(true, it)
                        }
                        OuterDeadZoneRow(stringResource(R.string.xd_ct_right), options.rightStickOuterDeadzone) {
                            onOuterDeadzoneChange(false, it)
                        }
                        Text(stringResource(R.string.xd_ct_outer_dz_hint), style = XdText.small, color = c.fg3)
                    }
                    if (device.hasGyro) Text(gyro?.let { stringResource(R.string.ct_gyro, it[0], it[1], it[2]) } ?: stringResource(R.string.ct_gyro_wait),
                        style = XdText.mono.copy(fontSize = 12.sp), color = c.fg2)
                    val usesSystemFallback = usesSystemRumbleFallback(
                        deviceHasVibrator = device.canVibrate,
                        systemFallbackAvailable = device.systemFallbackAvailable,
                        fallbackEnabled = options.deviceVibratorFallback,
                        slot = slot,
                    )
                    if (device.canVibrate || usesSystemFallback) {
                        val own = rumble.own(device.descriptor)
                        val effective = own ?: default
                        if (usesSystemFallback) {
                            XdNote(stringResource(R.string.ct_system_motor_fallback), tone = NoteTone.INFO, icon = XdIcons.info)
                        }
                        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            XdButton(stringResource(R.string.ct_game_rumble, own?.let { rumbleLabel(it) } ?: stringResource(R.string.ct_rumble_default)), {
                                // Default → Off → Low → Medium → High → default again.
                                rumble.set(device.descriptor, when (own) { null -> RumbleIntensity.OFF; RumbleIntensity.HIGH -> null; else -> own.next() })
                            }, Modifier.heightIn(min = 48.dp), size = XdButtonSize.SM)
                            if (device.connected) {
                                // Nothing vibrates on its own: one button per motor the device really has.
                                val motors = remember(device.id, device.canVibrate, usesSystemFallback) {
                                    val found = motorsOf?.invoke(device)
                                        ?: InputDevice.getDevice(device.id)?.let { PadMotors.motorCount(context, it) } ?: 0
                                    found.coerceAtLeast(1)
                                }
                                motorSides(motors).forEach { side ->
                                    val label = if (motors < 2) R.string.ct_vibrate else when (side) {
                                        MotorSide.LEFT -> R.string.ct_motor_left
                                        MotorSide.RIGHT -> R.string.ct_motor_right
                                        MotorSide.BOTH -> R.string.ct_motor_both
                                    }
                                    XdButton(
                                        stringResource(label),
                                        {
                                            if (motors < 2) InputDevices.vibrate(context, device.id, effective, allowSystemFallback = usesSystemFallback)
                                            else InputDevice.getDevice(device.id)?.let {
                                                val (left, right) = motorAmplitudes(side, rumbleAmplitude(0xFFFFL, effective))
                                                PadMotors.vibrateSides(it, left, right, 300L)
                                            }
                                        },
                                        Modifier.heightIn(min = 48.dp),
                                        kind = XdButtonKind.GHOST,
                                        size = XdButtonSize.SM,
                                        icon = XdIcons.vibrate,
                                        enabled = effective != RumbleIntensity.OFF,
                                    )
                                }
                            }
                        }
                    } else Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        XdNote(stringResource(R.string.ct_no_motor))
                        if (device.connected && hasHandheldMotor) XdButton(stringResource(R.string.x360_ct_handheld_motor), { onBorrow(device) },
                            Modifier.heightIn(min = 48.dp), size = XdButtonSize.SM, icon = XdIcons.vibrate)
                    }
                }
            }
            if (wide) Row(horizontalArrangement = Arrangement.spacedBy(18.dp)) {
                Box(Modifier.weight(1.1f)) { drawing() }
                Box(Modifier.weight(1f)) { readings() }
            } else Column(verticalArrangement = Arrangement.spacedBy(14.dp)) { drawing(); readings() }
        }
    }
}

/** Which of the connected controllers the pad shows, when there are several. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun DevicePicker(devices: List<TestedDevice>, shownId: Int?, onPick: (Int) -> Unit) {
    val c = Xd.colors
    val shape = xdRound(50.dp)
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        devices.forEach { device ->
            val on = device.id == shownId
            Text(device.name, style = XdText.chip.copy(fontSize = 12.sp), color = if (on) c.onAcc else c.fg2, maxLines = 1, overflow = TextOverflow.Ellipsis,
                modifier = Modifier.minimumInteractiveComponentSize().widthIn(max = 220.dp).height(30.dp).clip(shape).background(if (on) c.accFill else c.s2)
                    .clickable { onPick(device.id) }.padding(horizontal = 12.dp, vertical = 6.dp))
        }
    }
}

@Composable
private fun CheckChip(name: String, pressed: Boolean, seen: Boolean) {
    val c = Xd.colors
    val shape = xdRound(50.dp)
    Row(
        Modifier.height(28.dp).clip(shape)
            .background(when { pressed -> c.accFill; seen -> c.acc.copy(alpha = 0.16f); else -> c.s2 })
            .then(if (seen && !pressed) Modifier.border(1.dp, c.acc.copy(alpha = 0.5f), shape) else Modifier)
            .padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        Text(name, style = XdText.chip.copy(fontSize = 12.sp), color = if (pressed) c.onAcc else if (seen) c.fg else c.fg2, maxLines = 1)
        if (seen && !pressed) Icon(XdIcons.check, null, Modifier.size(13.dp), tint = c.accText)
    }
}

@Composable
private fun Trigger(name: String, value: Float) {
    val c = Xd.colors
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Text(name, style = XdText.labelSm, color = c.fg2, modifier = Modifier.width(26.dp))
        Box(Modifier.weight(1f).height(8.dp).clip(RoundedCornerShape(50)).background(c.s3)) {
            Box(Modifier.fillMaxWidth(value.coerceIn(0f, 1f)).height(8.dp).clip(RoundedCornerShape(50)).background(c.acc))
        }
        Text(n2(value) + if (value > 0.5f) " " + stringResource(R.string.ct_pressed) else "", style = XdText.mono.copy(fontSize = 11.5.sp),
            color = c.fg, modifier = Modifier.widthIn(min = 44.dp))
    }
}

@Composable
private fun DeadZoneRow(side: String, s: Setting, editing: GlobalSettingsEditing) {
    val raw = editing.raw(s)
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(side, style = XdText.bodySm, color = Xd.colors.fg2, modifier = Modifier.weight(1f))
        XdStepper(valueLabel(s, raw),
            { stepped(s, raw, -1, wrap = false)?.let { editing.set(s, it) } },
            { stepped(s, raw, 1, wrap = false)?.let { editing.set(s, it) } },
            canPrevious = (raw.toFloatOrNull() ?: 0f) > 0f, canNext = (raw.toFloatOrNull() ?: 0f) < 0.3f, minLabelWidth = 56.dp)
    }
}

@Composable
private fun OuterDeadZoneRow(side: String, value: Float, onChange: (Float) -> Unit) {
    val clean = StickRange.sanitizeOuterDeadzone(value)
    val label = if (clean <= 0f) stringResource(R.string.set_option_off) else StickRange.formatPercent(clean)
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(side, style = XdText.bodySm, color = Xd.colors.fg2, modifier = Modifier.weight(1f))
        XdStepper(
            label,
            { onChange(StickRange.stepOuterDeadzone(clean, -1)) },
            { onChange(StickRange.stepOuterDeadzone(clean, 1)) },
            canPrevious = clean > 0f,
            canNext = clean < StickRange.MAX_OUTER_DEADZONE - 1e-4f,
            minLabelWidth = 56.dp,
        )
    }
}

@Composable
private fun eventText(event: ControllerTestModel.Event): String = stringResource(when (event.kind) {
    ControllerTestModel.Event.Kind.CONNECTED -> R.string.ct_event_connected
    ControllerTestModel.Event.Kind.RECONNECTED -> R.string.ct_event_reconnected
    ControllerTestModel.Event.Kind.DISCONNECTED -> R.string.ct_event_disconnected
}, event.name)

private fun glyphName(style: ButtonGlyphStyle): Int = when (style) {
    ButtonGlyphStyle.AUTO -> R.string.menu_glyphs_auto
    ButtonGlyphStyle.XBOX -> R.string.ct_glyph_xbox
    ButtonGlyphStyle.PLAYSTATION -> R.string.ct_glyph_playstation
    ButtonGlyphStyle.NINTENDO -> R.string.ct_glyph_nintendo
}

/** One stick's circularity: the share of the turn still missing, then the mean error. */
@Composable
private fun Roundness(side: String, coverage: Float, error: Float?) {
    val c = Xd.colors
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(side, style = XdText.bodySm, color = c.fg2, modifier = Modifier.weight(1f))
        val state = when (error?.let { StickCircularity.grade(it) }) {
            null -> null
            StickCircularity.Grade.GOOD -> c.okTone
            StickCircularity.Grade.FAIR -> c.warnTone
            StickCircularity.Grade.POOR -> c.errorTone
        }
        Text(
            if (error == null) stringResource(R.string.ct_round_turn, (coverage * 100).toInt())
            else stringResource(R.string.ct_round_value, error),
            style = XdText.mono.copy(fontSize = 12.sp),
            color = state?.word ?: c.fg3,
            modifier = if (state == null) Modifier else Modifier.statePlate(c, state),
        )
    }
}

/** The stick's raw position over its dead zone: inside the inner circle the game gets nothing. */
@Composable
private fun Stick(x: Float, y: Float, deadZone: Float, outerDeadZone: Float, label: String, turn: StickCircularity,
                  /** Changes when [turn] was emptied in place, so its trail is drawn again. */ resets: Int) {
    val c = Xd.colors
    val outer = StickRange.sanitizeOuterDeadzone(outerDeadZone)
    val dead = hypot(x, y) < deadZone
    Column(horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(4.dp)) {
        Canvas(Modifier.size(78.dp)) {
            val radius = size.minDimension / 2f
            drawCircle(Color(0xFF1B211F), radius)
            drawCircle(Color.White.copy(alpha = 0.14f), radius, style = Stroke(2f))
            if (outer > 0f) {
                drawCircle(c.acc.copy(alpha = 0.45f), radius * (1f - outer).coerceIn(0f, 1f), style = Stroke(1.5f))
            }
            drawCircle(Color(0xFFE9A23B).copy(alpha = 0.25f), radius * deadZone.coerceIn(0f, 1f))
            drawCircle(Color(0xFFE9A23B).copy(alpha = 0.6f), radius * deadZone.coerceIn(0f, 1f), style = Stroke(1.5f))
            // The farthest the stick has reached each way: a round trail is a healthy stick.
            val trail = 1.5.dp.toPx()
            for (i in 0 until StickCircularity.SECTORS) {
                val j = (i + 1) % StickCircularity.SECTORS
                val from = turn.reachOf(i)
                val to = turn.reachOf(j)
                if (from <= 0f || to <= 0f) continue
                val a = StickCircularity.angleOf(i)
                val b = StickCircularity.angleOf(j)
                drawLine(c.fg2, center + Offset(cos(a), sin(a)) * (radius * from.coerceAtMost(1.15f)),
                    center + Offset(cos(b), sin(b)) * (radius * to.coerceAtMost(1.15f)), strokeWidth = trail)
            }
            drawCircle(if (dead) c.fg3 else c.acc, 7.dp.toPx(), center + Offset(x.coerceIn(-1f, 1f) * radius, y.coerceIn(-1f, 1f) * radius))
        }
        Text(label, style = XdText.small, color = c.fg3)
    }
}
