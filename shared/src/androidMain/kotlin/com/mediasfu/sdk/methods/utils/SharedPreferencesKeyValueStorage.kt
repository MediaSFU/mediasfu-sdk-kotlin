package com.mediasfu.sdk.methods.utils

import android.content.Context

/** Android store for rejoin credentials (participant-rejoin-v1), in the app's private SharedPreferences. */
class SharedPreferencesKeyValueStorage(context: Context) : MediasfuKeyValueStorage {
    private val prefs = context.applicationContext.getSharedPreferences("mediasfu_rejoin", Context.MODE_PRIVATE)

    override fun get(key: String): String? = prefs.getString(key, null)
    override fun set(key: String, value: String) { prefs.edit().putString(key, value).apply() }
    override fun remove(key: String) { prefs.edit().remove(key).apply() }
}
