namespace Waddle.Engine;

/// <summary>Least-recently-used cache limited by total cost. Use it from one thread only.</summary>
public sealed class LruCache<TKey, TValue>(long maxCost, Action<TValue>? evicted = null) where TKey : notnull
{
    private sealed record Entry(TKey Key, TValue Value, long Cost);

    private readonly Dictionary<TKey, LinkedListNode<Entry>> _entries = [];
    private readonly LinkedList<Entry> _order = [];   // most recently used first

    public long TotalCost { get; private set; }
    public int Count => _entries.Count;

    public bool TryGet(TKey key, out TValue value)
    {
        if (_entries.TryGetValue(key, out var node)) {
            _order.Remove(node);
            _order.AddFirst(node);
            value = node.Value.Value;
            return true;
        }
        value = default!;
        return false;
    }

    public void Add(TKey key, TValue value, long cost)
    {
        Remove(key);
        _entries[key] = _order.AddFirst(new Entry(key, value, cost));
        TotalCost += cost;
        // Keep the newest entry even if it is over the limit alone: it is what's on screen.
        while (TotalCost > maxCost && _order.Count > 1) Remove(_order.Last!.Value.Key);
    }

    public void Remove(TKey key)
    {
        if (!_entries.Remove(key, out var node)) return;
        _order.Remove(node);
        TotalCost -= node.Value.Cost;
        evicted?.Invoke(node.Value.Value);
    }

    public void RemoveWhere(Func<TKey, bool> match)
    {
        foreach (var key in _entries.Keys.Where(match).ToArray()) Remove(key);
    }

    public void Clear()
    {
        while (_order.Count > 0) Remove(_order.Last!.Value.Key);
    }
}
