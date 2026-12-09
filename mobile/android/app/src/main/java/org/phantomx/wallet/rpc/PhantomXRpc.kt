package org.phantomx.wallet.rpc

import java.util.concurrent.TimeUnit
import okhttp3.Credentials
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject

class RpcException(message: String, val code: Int = 0) : Exception(message)

/**
 * Minimal PhantomX JSON-RPC client.
 *
 * Request: `{"id","method","params":{...}}` with HTTP Basic auth
 * (`admin:<rpc token>`), matching `src/rpc/http_server.cpp`.
 * Response: `{"id","result":{...},"error":null|{code,message}}`.
 */
class PhantomXRpc(
    private val baseUrl: () -> String,
    private val token: () -> String,
    private val client: OkHttpClient = defaultClient()
) {
    fun call(method: String, params: Map<String, Any> = emptyMap()): JSONObject {
        val paramsJson = JSONObject()
        for ((key, value) in params) paramsJson.put(key, value)
        val payload = JSONObject().apply {
            put("id", "android")
            put("method", method)
            put("params", paramsJson)
        }
        val request = Request.Builder()
            .url(baseUrl())
            .header("Authorization", Credentials.basic("admin", token()))
            .post(payload.toString().toRequestBody(JSON))
            .build()
        client.newCall(request).execute().use { response ->
            val text = response.body?.string().orEmpty()
            if (!response.isSuccessful) throw RpcException("HTTP ${response.code}: $text")
            val json = try {
                JSONObject(text)
            } catch (e: Exception) {
                throw RpcException("Invalid RPC response: ${e.message}")
            }
            if (!json.isNull("error")) {
                val error = json.optJSONObject("error")
                throw RpcException(
                    error?.optString("message").orEmpty().ifEmpty { "RPC error" },
                    error?.optInt("code") ?: 0
                )
            }
            return json.optJSONObject("result") ?: JSONObject()
        }
    }

    fun blockCount(): Long =
        call("getblockcount").optString("block_count").toLongOrNull() ?: -1L

    fun connectionCount(): Long =
        call("getconnectioncount").optString("count").toLongOrNull() ?: 0L

    companion object {
        private val JSON = "application/json".toMediaType()

        private fun defaultClient(): OkHttpClient = OkHttpClient.Builder()
            .connectTimeout(10, TimeUnit.SECONDS)
            .readTimeout(30, TimeUnit.SECONDS)
            .build()
    }
}
