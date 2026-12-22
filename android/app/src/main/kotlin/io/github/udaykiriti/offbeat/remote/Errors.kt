package io.github.udaykiriti.offbeat.remote

import java.io.IOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketTimeoutException
import java.net.UnknownHostException

/** Thrown before any request leaves while the phone is not on Wi-Fi or cable. */
class OffWifiException : IOException("not on Wi-Fi")

/** What went wrong talking to offbeat, in the few kinds a person can act on. The UI words each one. */
enum class NetProblem { OFF_WIFI, NO_ANSWER, SLOW, NOT_PAIRED, TOO_MANY, REFUSED, OTHER }

fun problemOf(e: Throwable): NetProblem = when (e) {
    is OffWifiException -> NetProblem.OFF_WIFI
    is ApiException -> when (e.status) { 401 -> NetProblem.NOT_PAIRED; 429 -> NetProblem.TOO_MANY; else -> NetProblem.REFUSED }
    is SocketTimeoutException -> NetProblem.SLOW
    is ConnectException, is NoRouteToHostException, is UnknownHostException -> NetProblem.NO_ANSWER
    else -> if (e.cause != null && e.cause !== e) problemOf(e.cause!!) else NetProblem.OTHER
}
