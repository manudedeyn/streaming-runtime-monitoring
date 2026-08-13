using System;
using System.Runtime.InteropServices;
using System.Text;

namespace StreamMonitor;

public enum StreamPushResult
{
    Reject   = 1,
    More     = 2,
    Snapshot = 3
}

/// <summary>
/// P/Invoke wrapper around the generic stream_monitor_api (stream_monitor.dll).
///
/// Wraps a single long-running push-parser state.  Events from any number of
/// monitored subjects are fed in arrival order.  The speculative-prefix
/// callback fires automatically when a complete phrase is recognised; call
/// <see cref="GetSnapshotJson"/> to retrieve the computed attributes as JSON.
///
/// This class knows nothing about the grammar or its attribute types — all
/// grammar-specific logic lives in stream_monitor.dll.
/// </summary>
public sealed class StreamParserSession : IDisposable
{
    private const string DllName = "stream_monitor";

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern IntPtr stream_session_create();

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern void stream_session_destroy(IntPtr session);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl,
               CharSet = CharSet.Ansi, BestFitMapping = false)]
    private static extern int stream_session_push_named(
        IntPtr session,
        [MarshalAs(UnmanagedType.LPStr)] string eventName,
        [MarshalAs(UnmanagedType.LPStr)] string subjectId,
        long   timestampMs);

    [DllImport(DllName, CallingConvention = CallingConvention.Cdecl)]
    private static extern int stream_session_get_snapshot_json(
        IntPtr session,
        [Out, MarshalAs(UnmanagedType.LPArray, SizeParamIndex = 2)] byte[] buf,
        int    bufSz);

    // ─────────────────────────────────────────────────────────────────

    private IntPtr _handle;
    private bool   _disposed;

    public StreamParserSession()
    {
        _handle = stream_session_create();
        if (_handle == IntPtr.Zero)
            throw new InvalidOperationException(
                "Failed to create streaming parser session.");
    }

    /// <summary>
    /// Push one event by canonical name into the session.
    /// Returns Snapshot when a complete phrase was recognised (call
    /// GetSnapshotJson), More while still in progress, or Reject on error.
    /// </summary>
    public StreamPushResult PushNamed(string eventName, string subjectId, long timestampMs)
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        return (StreamPushResult)stream_session_push_named(
            _handle, eventName, subjectId, timestampMs);
    }

    /// <summary>
    /// Returns the latest computed attributes as a JSON string, or null if no
    /// phrase has completed yet.  The JSON schema is defined by the DLL.
    /// </summary>
    public string? GetSnapshotJson()
    {
        ObjectDisposedException.ThrowIf(_disposed, this);
        var buf = new byte[4096];
        int n = stream_session_get_snapshot_json(_handle, buf, buf.Length);
        if (n <= 0) return null;
        return Encoding.UTF8.GetString(buf, 0, n);
    }

    public void Dispose()
    {
        if (!_disposed)
        {
            stream_session_destroy(_handle);
            _handle   = IntPtr.Zero;
            _disposed = true;
        }
    }
}
