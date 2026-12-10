package dev.vorlie.iotastudio

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectHorizontalDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import org.json.JSONObject
import kotlin.math.roundToInt

private val PanelBg = Color(0xEB10141E)
private val CardBg = Color(0xFF171C2A)
private val CardFill = Color(0x3338D4FF)
private val CardFillActive = Color(0x4D38D4FF)
private val PanelBorder = Color(0xFF283146)
private val Accent = Color(0xFF38D4FF)
private val TextPrimary = Color(0xFFF1F5F9)
private val TextMuted = Color(0xFF94A3B8)

private val ColorSwatches = listOf(
    0xFFFFFFFF.toInt(),
    0xFF38D4FF.toInt(),
    0xFFFFB84D.toInt(),
    0xFFFF5E7E.toInt(),
    0xFFA855F7.toInt(),
    0xFF34D399.toInt(),
    0xFF60A5FA.toInt(),
    0xFF0B0D12.toInt(),
)

data class SceneSnapshot(
    val mainCompIndex: Int,
    val compositions: List<CompSnapshot>,
)

data class CompSnapshot(
    val index: Int,
    val name: String,
    val layers: List<LayerSnapshot>,
)

data class LayerSnapshot(
    val elemIndex: Int,
    val effectIndex: Int,
    val name: String,
    val type: String,
    val visible: Boolean,
    val props: List<PropSnapshot>,
)

data class PropSnapshot(
    val key: String,
    val label: String,
    val kind: String,
    val floatVal: Float = 0f,
    val intVal: Int = 0,
    val boolVal: Boolean = false,
    val colorVal: Int = 0xFFFFFFFF.toInt(),
    val min: Float = 0f,
    val max: Float = 1f,
)

fun parseSceneSnapshot(jsonText: String): SceneSnapshot {
    if (jsonText.isBlank()) return SceneSnapshot(0, emptyList())
    val root = JSONObject(jsonText)
    val mainIdx = root.optInt("mainCompIndex", 0)
    val compsArr = root.optJSONArray("compositions") ?: return SceneSnapshot(mainIdx, emptyList())
    val comps = ArrayList<CompSnapshot>(compsArr.length())
    for (i in 0 until compsArr.length()) {
        val cObj = compsArr.getJSONObject(i)
        val layersArr = cObj.optJSONArray("layers")
        val layers = ArrayList<LayerSnapshot>()
        if (layersArr != null) {
            for (j in 0 until layersArr.length()) {
                val lObj = layersArr.getJSONObject(j)
                val propsArr = lObj.optJSONArray("props")
                val props = ArrayList<PropSnapshot>()
                if (propsArr != null) {
                    for (k in 0 until propsArr.length()) {
                        val pObj = propsArr.getJSONObject(k)
                        props.add(
                            PropSnapshot(
                                key = pObj.getString("key"),
                                label = pObj.optString("label", pObj.getString("key")),
                                kind = pObj.getString("kind"),
                                floatVal = pObj.optDouble("floatVal", 0.0).toFloat(),
                                intVal = pObj.optInt("intVal", 0),
                                boolVal = pObj.optBoolean("boolVal", false),
                                colorVal = pObj.optInt("colorVal", 0xFFFFFFFF.toInt()),
                                min = pObj.optDouble("min", 0.0).toFloat(),
                                max = pObj.optDouble("max", 1.0).toFloat(),
                            )
                        )
                    }
                }
                layers.add(
                    LayerSnapshot(
                        elemIndex = lObj.getInt("elemIndex"),
                        effectIndex = lObj.getInt("effectIndex"),
                        name = lObj.optString("name", "Layer"),
                        type = lObj.optString("type", ""),
                        visible = lObj.optBoolean("visible", true),
                        props = props,
                    )
                )
            }
        }
        comps.add(
            CompSnapshot(
                index = cObj.getInt("index"),
                name = cObj.optString("name", "Comp"),
                layers = layers,
            )
        )
    }
    return SceneSnapshot(mainIdx, comps)
}

@Composable
fun InspectorPanel(
    scene: SceneSnapshot,
    onSceneMutated: () -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
) {
    var selectedCompIdx by remember(scene.compositions.size) {
        mutableIntStateOf(scene.mainCompIndex.coerceIn(0, (scene.compositions.size - 1).coerceAtLeast(0)))
    }
    var selectedLayerPos by remember(selectedCompIdx, scene.compositions.size) {
        val compLayers = scene.compositions.getOrNull(selectedCompIdx)?.layers.orEmpty()
        val firstVisual = compLayers.indexOfFirst { it.type != "SoundKeys" && it.type != "AudioProvider" }
        mutableIntStateOf(if (firstVisual >= 0) firstVisual else 0)
    }

    val comp = scene.compositions.getOrNull(selectedCompIdx)
    val layers = comp?.layers.orEmpty()
    val safeLayerPos = selectedLayerPos.coerceIn(0, (layers.size - 1).coerceAtLeast(0))
    val activeLayer = layers.getOrNull(safeLayerPos)

    Surface(
        color = PanelBg,
        shape = RoundedCornerShape(14.dp),
        border = BorderStroke(1.dp, PanelBorder),
        modifier = modifier
    ) {
        Column(modifier = Modifier.fillMaxSize().padding(10.dp)) {
            // Compact Header + gesture hint
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    Text(
                        text = "INSPECTOR",
                        color = TextPrimary,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.3.sp
                    )
                    Text(
                        text = "drag ↔ · 2×tap reset",
                        color = TextMuted,
                        fontSize = 9.sp
                    )
                }
                Surface(
                    onClick = onClose,
                    color = CardBg,
                    shape = RoundedCornerShape(6.dp),
                    border = BorderStroke(1.dp, PanelBorder)
                ) {
                    Text(
                        text = "✕",
                        color = TextMuted,
                        fontSize = 11.sp,
                        modifier = Modifier.padding(horizontal = 8.dp, vertical = 3.dp)
                    )
                }
            }

            // Composition tabs (shown if multi-comp project like Black Hole)
            if (scene.compositions.size > 1) {
                Spacer(modifier = Modifier.height(6.dp))
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(5.dp)
                ) {
                    scene.compositions.forEachIndexed { idx, c ->
                        val active = idx == selectedCompIdx
                        Surface(
                            onClick = {
                                selectedCompIdx = idx
                                selectedLayerPos = 0
                            },
                            color = if (active) Accent.copy(alpha = 0.18f) else CardBg,
                            shape = RoundedCornerShape(6.dp),
                            border = BorderStroke(1.dp, if (active) Accent else PanelBorder)
                        ) {
                            Text(
                                text = c.name,
                                color = if (active) Accent else TextMuted,
                                fontSize = 10.sp,
                                fontWeight = if (active) FontWeight.SemiBold else FontWeight.Normal,
                                modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp)
                            )
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(6.dp))

            // Layer chips with live visibility toggle dot
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(5.dp)
            ) {
                layers.forEachIndexed { idx, layer ->
                    val selected = idx == safeLayerPos
                    Surface(
                        onClick = { selectedLayerPos = idx },
                        color = if (selected) Accent.copy(alpha = 0.16f) else CardBg,
                        shape = RoundedCornerShape(7.dp),
                        border = BorderStroke(1.dp, if (selected) Accent else PanelBorder)
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 5.dp)
                        ) {
                            Box(
                                modifier = Modifier
                                    .size(9.dp)
                                    .clip(CircleShape)
                                    .background(if (layer.visible) Accent else TextMuted.copy(alpha = 0.3f))
                                    .clickable {
                                        if (comp != null) {
                                            IotaNative.nativeSetLayerVisible(
                                                comp.index,
                                                layer.elemIndex,
                                                layer.effectIndex,
                                                !layer.visible
                                            )
                                            onSceneMutated()
                                        }
                                    }
                            )
                            Spacer(modifier = Modifier.width(6.dp))
                            Text(
                                text = layer.name,
                                color = if (layer.visible) TextPrimary else TextMuted,
                                fontSize = 11.sp,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(6.dp))
            HorizontalDivider(color = PanelBorder, thickness = 1.dp)
            Spacer(modifier = Modifier.height(5.dp))

            // Active layer property controls
            if (comp == null || activeLayer == null) {
                Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                    Text("No editable layers", color = TextMuted, fontSize = 12.sp)
                }
            } else {
                LazyColumn(
                    modifier = Modifier.fillMaxSize(),
                    verticalArrangement = Arrangement.spacedBy(5.dp)
                ) {
                    item(key = "layer_vis_${comp.index}_${activeLayer.elemIndex}_${activeLayer.effectIndex}") {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(38.dp)
                                .clip(RoundedCornerShape(8.dp))
                                .background(CardBg)
                                .border(1.dp, PanelBorder, RoundedCornerShape(8.dp))
                                .padding(horizontal = 10.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                                modifier = Modifier.weight(1f)
                            ) {
                                Text(
                                    text = activeLayer.name,
                                    color = TextPrimary,
                                    fontSize = 11.sp,
                                    fontWeight = FontWeight.SemiBold,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis
                                )
                                Text(
                                    text = activeLayer.type,
                                    color = TextMuted,
                                    fontSize = 10.sp,
                                    maxLines = 1
                                )
                            }
                            Switch(
                                checked = activeLayer.visible,
                                onCheckedChange = { checked ->
                                    IotaNative.nativeSetLayerVisible(
                                        comp.index,
                                        activeLayer.elemIndex,
                                        activeLayer.effectIndex,
                                        checked
                                    )
                                    onSceneMutated()
                                },
                                colors = SwitchDefaults.colors(
                                    checkedThumbColor = Color(0xFF04131A),
                                    checkedTrackColor = Accent,
                                    uncheckedTrackColor = PanelBorder
                                ),
                                modifier = Modifier.scale(0.76f)
                            )
                        }
                    }

                    itemsIndexed(
                        items = activeLayer.props,
                        key = { _, p -> "${comp.index}_${activeLayer.elemIndex}_${activeLayer.effectIndex}_${p.key}" }
                    ) { _, prop ->
                        PropertyRow(
                            compIdx = comp.index,
                            elemIdx = activeLayer.elemIndex,
                            effectIdx = activeLayer.effectIndex,
                            prop = prop,
                            onCommitted = onSceneMutated
                        )
                    }
                }
            }
        }
    }
}

/**
 * Fat-finger-proof dense numeric scrub bar:
 * - No single-tap jump (prevents accidental huge value jumps while scrolling or tapping)
 * - Relative horizontal drag adjusts value smoothly (vertical drag scrolls the list cleanly)
 * - Double-tap resets to the value when this layer was opened
 * - Flanking − / + step buttons allow precise 1% or ±1 nudges
 */
@Composable
private fun ScrubNumberBar(
    label: String,
    value: Float,
    initialValue: Float,
    min: Float,
    max: Float,
    step: Float,
    valueText: String,
    onValueChanged: (Float) -> Unit,
    onValueCommitted: () -> Unit,
) {
    val lo = min
    val hi = if (max > min) max else min + 1f
    val span = (hi - lo).coerceAtLeast(1e-5f)
    var barWidthPx by remember { mutableIntStateOf(1) }
    var isDragging by remember { mutableStateOf(false) }
    val latestValue = remember { mutableFloatStateOf(value) }
    latestValue.floatValue = value

    val fraction = ((value - lo) / span).coerceIn(0f, 1f)

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .height(36.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp)
    ) {
        // Precise − nudge button
        Surface(
            onClick = {
                val next = (latestValue.floatValue - step).coerceIn(lo, hi)
                onValueChanged(next)
                onValueCommitted()
            },
            color = CardBg,
            shape = RoundedCornerShape(7.dp),
            border = BorderStroke(1.dp, PanelBorder),
            modifier = Modifier.size(width = 28.dp, height = 36.dp)
        ) {
            Box(contentAlignment = Alignment.Center) {
                Text("−", color = TextMuted, fontSize = 13.sp, fontWeight = FontWeight.Bold)
            }
        }

        // Relative horizontal scrub bar (no tap-to-jump!)
        Box(
            modifier = Modifier
                .weight(1f)
                .fillMaxHeight()
                .clip(RoundedCornerShape(7.dp))
                .background(CardBg)
                .border(
                    width = 1.dp,
                    color = if (isDragging) Accent else PanelBorder,
                    shape = RoundedCornerShape(7.dp)
                )
                .onSizeChanged { barWidthPx = it.width.coerceAtLeast(1) }
                .pointerInput(lo, hi, initialValue) {
                    detectTapGestures(
                        onDoubleTap = {
                            val reset = initialValue.coerceIn(lo, hi)
                            onValueChanged(reset)
                            onValueCommitted()
                        }
                    )
                }
                .pointerInput(lo, hi) {
                    detectHorizontalDragGestures(
                        onDragStart = { isDragging = true },
                        onDragEnd = {
                            isDragging = false
                            onValueCommitted()
                        },
                        onDragCancel = {
                            isDragging = false
                            onValueCommitted()
                        },
                        onHorizontalDrag = { change, dragAmount ->
                            change.consume()
                            val deltaNorm = dragAmount / barWidthPx.toFloat()
                            val next = (latestValue.floatValue + deltaNorm * span).coerceIn(lo, hi)
                            onValueChanged(next)
                        }
                    )
                }
        ) {
            // Subtle fill bar showing current normalized value
            Box(
                modifier = Modifier
                    .fillMaxHeight()
                    .fillMaxWidth(fraction)
                    .background(if (isDragging) CardFillActive else CardFill)
            )
            // Bottom accent hairline for crisp readability
            Box(
                modifier = Modifier
                    .align(Alignment.BottomStart)
                    .height(2.dp)
                    .fillMaxWidth(fraction)
                    .background(Accent.copy(alpha = if (isDragging) 1f else 0.7f))
            )

            Row(
                modifier = Modifier
                    .fillMaxSize()
                    .padding(horizontal = 9.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text(
                    text = label,
                    color = TextPrimary,
                    fontSize = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
                Spacer(modifier = Modifier.width(6.dp))
                Text(
                    text = valueText,
                    color = if (isDragging) TextPrimary else Accent,
                    fontFamily = FontFamily.Monospace,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Medium
                )
            }
        }

        // Precise + nudge button
        Surface(
            onClick = {
                val next = (latestValue.floatValue + step).coerceIn(lo, hi)
                onValueChanged(next)
                onValueCommitted()
            },
            color = CardBg,
            shape = RoundedCornerShape(7.dp),
            border = BorderStroke(1.dp, PanelBorder),
            modifier = Modifier.size(width = 28.dp, height = 36.dp)
        ) {
            Box(contentAlignment = Alignment.Center) {
                Text("+", color = TextMuted, fontSize = 13.sp, fontWeight = FontWeight.Bold)
            }
        }
    }
}

@Composable
private fun PropertyRow(
    compIdx: Int,
    elemIdx: Int,
    effectIdx: Int,
    prop: PropSnapshot,
    onCommitted: () -> Unit,
) {
    when (prop.kind) {
        "float" -> {
            val initialVal = remember(compIdx, elemIdx, effectIdx, prop.key) { prop.floatVal }
            var localVal by remember(prop.key, prop.floatVal) { mutableFloatStateOf(prop.floatVal) }
            val span = (prop.max - prop.min).coerceAtLeast(0.01f)
            val step = (span / 50f).coerceAtLeast(0.01f)
            ScrubNumberBar(
                label = prop.label,
                value = localVal,
                initialValue = initialVal,
                min = prop.min,
                max = prop.max,
                step = step,
                valueText = "%.2f".format(localVal),
                onValueChanged = { v ->
                    localVal = v
                    IotaNative.nativeSetPropertyFloat(compIdx, elemIdx, effectIdx, prop.key, v)
                },
                onValueCommitted = onCommitted
            )
        }

        "int" -> {
            val initialVal = remember(compIdx, elemIdx, effectIdx, prop.key) { prop.intVal.toFloat() }
            var localVal by remember(prop.key, prop.intVal) { mutableFloatStateOf(prop.intVal.toFloat()) }
            val hi = if (prop.max > prop.min) prop.max else prop.min + 10f
            ScrubNumberBar(
                label = prop.label,
                value = localVal,
                initialValue = initialVal,
                min = prop.min,
                max = hi,
                step = 1f,
                valueText = "${localVal.roundToInt()}",
                onValueChanged = { v ->
                    localVal = v
                    IotaNative.nativeSetPropertyInt(compIdx, elemIdx, effectIdx, prop.key, v.roundToInt())
                },
                onValueCommitted = onCommitted
            )
        }

        "bool" -> {
            var checked by remember(prop.key, prop.boolVal) { mutableStateOf(prop.boolVal) }
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(36.dp)
                    .clip(RoundedCornerShape(7.dp))
                    .background(CardBg)
                    .border(1.dp, PanelBorder, RoundedCornerShape(7.dp))
                    .padding(horizontal = 9.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text(
                    text = prop.label,
                    color = TextPrimary,
                    fontSize = 11.sp,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
                Switch(
                    checked = checked,
                    onCheckedChange = { v ->
                        checked = v
                        IotaNative.nativeSetPropertyBool(compIdx, elemIdx, effectIdx, prop.key, v)
                        onCommitted()
                    },
                    colors = SwitchDefaults.colors(
                        checkedThumbColor = Color(0xFF04131A),
                        checkedTrackColor = Accent,
                        uncheckedTrackColor = PanelBorder
                    ),
                    modifier = Modifier.scale(0.76f)
                )
            }
        }

        "color" -> {
            var currentArgb by remember(prop.key, prop.colorVal) { mutableIntStateOf(prop.colorVal) }
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(7.dp))
                    .background(CardBg)
                    .border(1.dp, PanelBorder, RoundedCornerShape(7.dp))
                    .padding(horizontal = 9.dp, vertical = 6.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(prop.label, color = TextPrimary, fontSize = 11.sp)
                    Box(
                        modifier = Modifier
                            .size(16.dp)
                            .clip(CircleShape)
                            .background(Color(currentArgb))
                            .border(1.dp, PanelBorder, CircleShape)
                    )
                }
                Spacer(modifier = Modifier.height(5.dp))
                Row(
                    modifier = Modifier.horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    ColorSwatches.forEach { swatch ->
                        val active = (swatch and 0x00FFFFFF) == (currentArgb and 0x00FFFFFF)
                        Box(
                            modifier = Modifier
                                .size(24.dp)
                                .clip(CircleShape)
                                .background(Color(swatch))
                                .border(
                                    width = if (active) 2.dp else 1.dp,
                                    color = if (active) Accent else PanelBorder,
                                    shape = CircleShape
                                )
                                .clickable {
                                    currentArgb = swatch
                                    IotaNative.nativeSetPropertyColor(compIdx, elemIdx, effectIdx, prop.key, swatch)
                                    onCommitted()
                                }
                        )
                    }
                }
            }
        }
    }
}
