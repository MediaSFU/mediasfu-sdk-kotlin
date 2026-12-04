package com.mediasfu.sdk.methods.utils

import com.mediasfu.sdk.network.mediaSfuJson
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.longOrNull

/*
 * Extras in, raw out (mediasfu-request-extra-v1, Dec 2026).
 *
 * `extra` on the room options sends a field the server supports before this SDK types it; `raw` on the results reads
 * a reply field the same way. The server stays the authority that validates both: the SDK only passes them through,
 * so an app can use a new server feature the day it ships, with no SDK update.
 */

/**
 * Keys `extra` can never set: what the request is (`action`), who sends it (`userName`), which room it joins
 * (`meetingID`), and the credentials, which travel in the Authorization header and never in the body.
 */
val MEDIASFU_PROTECTED_REQUEST_KEYS: Set<String> = setOf("action", "userName", "meetingID", "apiUserName", "apiKey", "extra")

/** The body to send: [typed] as given, plus each [extra] field that [typed] does not send. Protected keys are ignored. */
fun withMediaSfuExtra(typed: JsonObject, extra: JsonObject?): JsonObject {
    if (extra.isNullOrEmpty()) return typed
    val body = LinkedHashMap<String, JsonElement>(typed)
    for ((key, value) in extra) {
        if (key in MEDIASFU_PROTECTED_REQUEST_KEYS) continue
        val current = body[key]
        if (current == null || current is JsonNull) body[key] = value
    }
    return JsonObject(body)
}

/** A JSON value from a plain Kotlin (or Swift) value: maps, lists, strings, numbers, booleans and null. */
fun mediaSfuJsonElementOf(value: Any?): JsonElement = when (value) {
    null -> JsonNull
    is JsonElement -> value
    is String -> JsonPrimitive(value)
    is Boolean -> JsonPrimitive(value)
    is Number -> JsonPrimitive(value)
    is Map<*, *> -> JsonObject(value.entries.associate { (key, item) -> key.toString() to mediaSfuJsonElementOf(item) })
    is Iterable<*> -> JsonArray(value.map { mediaSfuJsonElementOf(it) })
    is Array<*> -> JsonArray(value.map { mediaSfuJsonElementOf(it) })
    else -> JsonPrimitive(value.toString())
}

/** An `extra` map from plain values, for example `mediaSfuJsonObjectOf(mapOf("futureFlag" to true))`. */
fun mediaSfuJsonObjectOf(map: Map<String, Any?>): JsonObject =
    JsonObject(map.mapValues { (_, value) -> mediaSfuJsonElementOf(value) })

/** A plain value from JSON (maps, lists, strings, numbers, booleans, null): easy to read from Kotlin or Swift. */
fun mediaSfuPlainValueOf(element: JsonElement?): Any? = when (element) {
    null, is JsonNull -> null
    is JsonObject -> element.mapValues { (_, value) -> mediaSfuPlainValueOf(value) }
    is JsonArray -> element.map { mediaSfuPlainValueOf(it) }
    is JsonPrimitive -> when {
        element.isString -> element.content
        element.booleanOrNull != null -> element.booleanOrNull
        element.longOrNull != null -> element.longOrNull
        else -> element.doubleOrNull ?: element.content
    }
}

/** `raw` as a plain map, for example `result.raw?.let { mediaSfuPlainMapOf(it) }`. */
fun mediaSfuPlainMapOf(json: JsonObject): Map<String, Any?> = json.mapValues { (_, value) -> mediaSfuPlainValueOf(value) }

/** The server's reply as a JSON object, or null when it is empty or not an object. */
internal fun parseMediaSfuReply(bodyText: String?): JsonObject? {
    if (bodyText.isNullOrBlank()) return null
    return runCatching { mediaSfuJson.parseToJsonElement(bodyText) as? JsonObject }.getOrNull()
}

/**
 * The fields of [map] that are not in [known] (and not protected), plus a nested `extra` map: kept as `extra` by
 * the map-based [createJoinRoom] so no unknown field is dropped. Null when there are none.
 */
internal fun mediaSfuExtraFrom(map: Map<String, Any?>, known: Set<String>): JsonObject? {
    val extra = LinkedHashMap<String, JsonElement>()
    when (val nested = map["extra"]) {
        is JsonObject -> extra.putAll(nested)
        is Map<*, *> -> nested.forEach { (key, value) -> extra[key.toString()] = mediaSfuJsonElementOf(value) }
        else -> Unit
    }
    for ((key, value) in map) {
        if (key in known || key in MEDIASFU_PROTECTED_REQUEST_KEYS) continue
        extra[key] = mediaSfuJsonElementOf(value)
    }
    MEDIASFU_PROTECTED_REQUEST_KEYS.forEach { extra.remove(it) }
    return if (extra.isEmpty()) null else JsonObject(extra)
}
