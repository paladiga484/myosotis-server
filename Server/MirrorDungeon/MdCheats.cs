using System.Text.Json;
using Resource;

namespace Server.MirrorDungeon;

/// <summary>The host's Mirror Dungeon overrides; every field off by default.</summary>
public sealed class MdCheatSettings
{
    /// <summary>Every E.G.O. gift the Mirror Dungeon's floors can hand out, from the run's start.</summary>
    public bool AllGifts { get; set; }

    /// <summary>Boss stages every boss node is drawn from (one boss's stages); empty: the floor's own.</summary>
    public List<int> Bosses { get; set; } = [];

    /// <summary>The variant every run is: 0 normal, 1 hard, 2 infinite, 3 extreme; null: the one picked.</summary>
    public int? Difficulty { get; set; }
}

/// <summary>One boss a run can be pointed at: its name and the stages (levels, floors) it has.</summary>
public sealed record MdBoss(string Name, List<int> Stages);

/// <summary>
/// Mirror Dungeon overrides for this server's host: every gift, a chosen boss, a chosen difficulty.
/// Server-wide (one machine, one host), kept in md-cheats.json beside Config.json, set through the
/// loopback mod-menu API. Boss names come from the game text the server already has (enemies, then
/// abnormality guides); a boss with no name there is called by its stage's map.
/// </summary>
public sealed class MdCheats(Common.Config config, MirrorDungeonData data, ILogger<MdCheats> logger)
{
    private static readonly JsonSerializerOptions JsonOptions =
        new(JsonSerializerDefaults.Web) { PropertyNameCaseInsensitive = true, WriteIndented = true };

    private readonly object _lock = new();
    private MdCheatSettings? _settings;
    private List<MdBoss>? _bosses;

    private string FilePath => config.ResolvePath("md-cheats.json");

    public MdCheatSettings Settings
    {
        get
        {
            lock (_lock)
                return Copy(_settings ??= Read());
        }
    }

    public void Save(MdCheatSettings settings)
    {
        lock (_lock)
        {
            _settings = Copy(settings);
            var tmp = FilePath + ".tmp";
            File.WriteAllText(tmp, JsonSerializer.Serialize(_settings, JsonOptions));
            File.Move(tmp, FilePath, overwrite: true);
        }
        logger.LogInformation("MD overrides: all gifts {Gifts}, boss stages [{Bosses}], difficulty {Difficulty}",
            settings.AllGifts, string.Join(", ", settings.Bosses), settings.Difficulty?.ToString() ?? "as picked");
    }

    /// <summary>Every gift any theme floor's pool holds, ascending.</summary>
    public List<int> AllGiftIds() =>
        data.ThemeFloors.Values.SelectMany(t => t.egoGiftPool).Distinct().Order().ToList();

    /// <summary>The variants a dungeon id has (for the difficulty choice).</summary>
    public IReadOnlyList<int> Difficulties(int dungeonId) => data.TypeIndexesFor(dungeonId);

    /// <summary>The variant a run entered as `picked` is made.</summary>
    public int DifficultyFor(int dungeonId, int picked)
    {
        var forced = Settings.Difficulty;
        return forced is int d && data.TypeIndexesFor(dungeonId).Contains(d) ? d : picked;
    }

    /// <summary>Points every boss node of a fresh map at the chosen boss. Returns how many.</summary>
    public int ApplyBoss(Types.Server.RandomDungeonMapFormat map, int seed)
    {
        var stages = Settings.Bosses;
        if (stages.Count == 0)
            return 0;
        var rng = new Random(seed);
        int n = 0;
        foreach (var node in map.ns.Where(n => n.e == MdEncounter.Boss))
        {
            node.eid = stages[rng.Next(stages.Count)];
            n++;
        }
        return n;
    }

    /// <summary>Puts every gift in a run. Returns how many were new.</summary>
    public int GiveAllGifts(Types.Server.MirrorDungeonSaveInfoFormat save)
    {
        var owned = save.currentInfo.spid;
        int before = owned.Count;
        foreach (var id in AllGiftIds())
            if (!owned.Contains(id))
                owned.Add(id);
        return owned.Count - before;
    }

    /// <summary>Every boss a theme floor can end on: the named ones alphabetically, then those named by map.</summary>
    public IReadOnlyList<MdBoss> Bosses()
    {
        lock (_lock)
            return _bosses ??= LoadBosses();
    }

    private List<MdBoss> LoadBosses()
    {
        var pool = data.ThemeFloors.Values.SelectMany(t => t.mapGenOption.bossPool).ToHashSet();
        var sd = config.StaticDataRoot();
        var stages = new Dictionary<int, JsonElement>();
        foreach (var file in Files(Path.Combine(sd, "battle-mirrordungeon"), "*.json"))
            foreach (var e in List(file))
                if (e.TryGetProperty("id", out var id) && id.TryGetInt32(out var sid) && pool.Contains(sid))
                    stages[sid] = e.Clone();

        var names = new Dictionary<int, string>();
        var resource = Path.GetFullPath(Path.Combine(sd, "..", ".."));
        foreach (var dir in new[] { Path.Combine(sd, "..", "names"), Path.Combine(resource, "LimbusStaticData", "Localize", "en") })
            foreach (var pattern in new[] { "EN_Enemies*.json", "EN_AbnormalityGuides*.json" })
                foreach (var file in Files(dir, pattern))
                    foreach (var e in List(file, "dataList"))
                        if (e.TryGetProperty("id", out var id) && id.TryGetInt32(out var uid)
                            && e.TryGetProperty("name", out var name) && name.GetString() is { } s
                            && s.Trim('?', ' ').Length > 0)          // "???": a hidden name, not one
                            names.TryAdd(uid, s);

        var byName = new SortedDictionary<string, List<int>>(StringComparer.OrdinalIgnoreCase);
        foreach (var sid in pool.Order())
        {
            var name = stages.TryGetValue(sid, out var stage) ? NameOf(stage, names) : $"stage {sid}";
            if (!byName.TryGetValue(name, out var list))
                byName[name] = list = [];
            list.Add(sid);
        }
        logger.LogInformation("MD bosses: {Count} named from {Stages} boss stages", byName.Count, pool.Count);
        // named bosses first, then the ones only their map names
        return byName.OrderBy(kv => kv.Key.EndsWith(" (map)", StringComparison.Ordinal))
            .Select(kv => new MdBoss(kv.Key, kv.Value)).ToList();
    }

    /// <summary>The stage's boss: its last unit that is named and alone of its kind; else its map.</summary>
    private static string NameOf(JsonElement stage, Dictionary<int, string> names)
    {
        var units = new List<int>();
        string map = "";
        if (stage.TryGetProperty("waveList", out var waves))
            foreach (var wave in waves.EnumerateArray())
            {
                if (map.Length == 0 && wave.TryGetProperty("battleMapInfo", out var info)
                    && info.TryGetProperty("mapName", out var m))
                    map = m.GetString() ?? "";
                if (wave.TryGetProperty("unitList", out var list))
                    foreach (var u in list.EnumerateArray())
                        if (u.TryGetProperty("unitID", out var id) && id.TryGetInt32(out var v))
                            units.Add(v);
            }
        var named = units.Where(names.ContainsKey).ToList();
        var single = named.LastOrDefault(u => units.Count(x => x == u) == 1);
        var main = single != 0 ? single : named.LastOrDefault();
        if (main != 0)
            return names[main];
        // "Ab_Grampus" -> "Grampus (map)", "Cp5_HeartEntrance3" -> "HeartEntrance3 (map)"
        var bare = map.Contains('_') ? map[(map.IndexOf('_') + 1)..] : map;
        return bare.Length > 0 ? $"{bare.Replace('_', ' ')} (map)" : "unnamed";
    }

    private static IEnumerable<string> Files(string dir, string pattern) =>
        Directory.Exists(dir) ? Directory.EnumerateFiles(dir, pattern).Order() : [];

    private IEnumerable<JsonElement> List(string file, string key = "list")
    {
        JsonDocument doc;
        try
        {
            var text = File.ReadAllText(file);
            doc = JsonDocument.Parse(text.TrimStart('﻿'));
        }
        catch (Exception e) when (e is IOException or JsonException)
        {
            logger.LogWarning("MD bosses: {File} unreadable ({Error})", file, e.Message);
            yield break;
        }
        using (doc)
            if (doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty(key, out var list)
                && list.ValueKind == JsonValueKind.Array)
                foreach (var e in list.EnumerateArray())
                    yield return e.Clone();
    }

    private MdCheatSettings Read()
    {
        try
        {
            if (File.Exists(FilePath))
                return JsonSerializer.Deserialize<MdCheatSettings>(File.ReadAllText(FilePath), JsonOptions) ?? new();
        }
        catch (Exception e) when (e is IOException or JsonException)
        {
            logger.LogWarning("md-cheats.json unreadable ({Error}): all overrides off", e.Message);
        }
        return new();
    }

    private static MdCheatSettings Copy(MdCheatSettings s) =>
        new() { AllGifts = s.AllGifts, Bosses = [.. s.Bosses], Difficulty = s.Difficulty };
}
