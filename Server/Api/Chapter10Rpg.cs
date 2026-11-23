using System.Text.Json;
using System.Text.Json.Nodes;
using Microsoft.AspNetCore.Mvc;
using Types.Server;

namespace Server.Api;

/// <summary>
/// Canto X's RPG (the Grand Magasin Sisyphe). The game keeps its run as tables of rows - where the
/// party stands, money, items, quests and their goals, cutscenes and dialogues seen, the floor's
/// objects and events, kills, shops, endings - and syncs them: every row carries a sequence
/// number and a delete flag, and a truncate drops every row up to a sequence (a fresh snapshot
/// follows it). The server keeps the latest of each row by its own key and answers with them.
/// Without these packets the game waited forever at the first one (Chapter10RPGGetGameStatus).
///
/// Stored as JSON per account in rpg/&lt;uid&gt;.json beside Config.json (live tables, the backup the
/// game's reset makes, and when each was saved).
/// </summary>
/// <summary>A packet's fields as they come (or go), untyped: the RPG rows are passed through.</summary>
public sealed class RpgBody
{
    [System.Text.Json.Serialization.JsonExtensionData]
    public JsonObject? Data { get; set; }
}

public partial class ApiController
{
    /// <summary>Each table's row key: the fields that name one row (none: the table holds one row).</summary>
    private static readonly Dictionary<string, string[]> RpgTables = new()
    {
        ["save"] = [], ["currency"] = [], ["items"] = ["instanceId"], ["quests"] = ["questId"],
        ["qgoals"] = ["questId", "stepIndex", "goalIndex"], ["cutscenes"] = ["cutsceneId"],
        ["dialogues"] = ["dialogueId"], ["stationaryObjs"] = ["objectId"], ["stationaryEvts"] = ["eventId"],
        ["npcKills"] = ["spawnId"], ["shops"] = ["shopId", "itemId"], ["events"] = ["eventId"],
        ["deadScenes"] = ["deadSceneId"], ["fieldDrops"] = ["floorKey", "tileX", "tileY", "itemId"],
        ["visitedFloors"] = ["floorKey"], ["endings"] = ["endingKey"], ["player"] = ["playerId"],
        ["egoStocks"] = ["attributeType"],
    };

    private static readonly object RpgLock = new();

    private string RpgFile(long uid) => _config.ResolvePath(Path.Combine("rpg", $"{uid}.json"));

    private JsonObject RpgLoad(long uid)
    {
        var file = RpgFile(uid);
        try
        {
            if (System.IO.File.Exists(file) && JsonNode.Parse(System.IO.File.ReadAllText(file)) is JsonObject doc)
                return doc;
        }
        catch (Exception e) when (e is IOException or JsonException)
        {
            _logger.LogWarning("Canto X save for uid {Uid} unreadable ({Error}): starting empty", uid, e.Message);
        }
        return new JsonObject { ["lastSeq"] = 0, ["live"] = new JsonObject(), ["backup"] = new JsonObject() };
    }

    private void RpgStore(long uid, JsonObject doc)
    {
        var file = RpgFile(uid);
        Directory.CreateDirectory(Path.GetDirectoryName(file)!);
        var tmp = file + ".tmp";
        System.IO.File.WriteAllText(tmp, doc.ToJsonString());
        System.IO.File.Move(tmp, file, overwrite: true);
    }

    private static JsonObject Table(JsonObject set, string name) =>
        set[name] as JsonObject ?? (JsonObject)(set[name] = new JsonObject());

    private static string RowKey(string table, JsonObject row) =>
        RpgTables[table].Length == 0 ? "0" : string.Join("|", RpgTables[table].Select(k => row[k]?.ToJsonString() ?? ""));

    private static long Seq(JsonNode? row) => row is JsonObject o ? Long(o["seq"]) : 0;

    /// <summary>A whole number however it was written (int, long, or a JSON number not yet typed).</summary>
    private static long Long(JsonNode? node) =>
        node is not JsonValue v ? 0
        : v.TryGetValue<long>(out var l) ? l
        : v.TryGetValue<int>(out var i) ? i
        : v.TryGetValue<JsonElement>(out var e) && e.ValueKind == JsonValueKind.Number && e.TryGetInt64(out var x) ? x
        : 0;

    /// <summary>A table's rows as the game reads them, oldest first.</summary>
    private static JsonArray Rows(JsonObject set, string table) =>
        new(Table(set, table).Select(kv => kv.Value!.DeepClone()).OrderBy(Seq).ToArray());

    private static HttpResponseFormat<RpgBody> RpgOk(JsonObject result, long packetId) => new()
    {
        serverInfo = new ServerInfo { version = "product" },
        state = "ok",
        result = new RpgBody { Data = result },
        packetId = packetId,
    };

    [HttpPost("Chapter10RPGGetGameStatus")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGGetGameStatus([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        lock (RpgLock)
        {
            var live = Table(RpgLoad(uid), "live");
            var save = Table(live, "save").Select(kv => kv.Value as JsonObject).FirstOrDefault();
            return RpgOk(new JsonObject
            {
                ["isInProgress"] = save is not null,
                ["endings"] = Rows(live, "endings"),
                ["enteredButton"] = save?["enteredButton"]?.DeepClone() ?? "",
            }, req.packetId);
        }
    }

    [HttpPost("Chapter10RPGGetSaveData")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGGetSaveData([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        lock (RpgLock)
        {
            var doc = RpgLoad(uid);
            var live = Table(doc, "live");
            var result = new JsonObject { ["lastSeq"] = doc["lastSeq"]?.DeepClone() ?? 0 };
            foreach (var table in RpgTables.Keys)
                result[table] = Rows(live, table);
            return RpgOk(result, req.packetId);
        }
    }

    [HttpPost("Chapter10RPGUpdateSaveData")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGUpdateSaveData([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        var p = req.parameters.Data ?? new JsonObject();
        lock (RpgLock)
        {
            var doc = RpgLoad(uid);
            var live = Table(doc, "live");
            long last = Long(doc["lastSeq"]);
            int applied = 0;
            // a truncate first: every row up to its sequence goes (the snapshot that follows replaces them)
            foreach (var t in p["truncates"] as JsonArray ?? [])
            {
                var upTo = Long(t?["upToSeq"]);
                foreach (var table in RpgTables.Keys)
                {
                    var rows = Table(live, table);
                    foreach (var key in rows.Where(kv => Seq(kv.Value) <= upTo).Select(kv => kv.Key).ToList())
                        rows.Remove(key);
                }
                last = Math.Max(last, Math.Max(upTo, Seq(t)));
                applied++;
            }
            foreach (var table in RpgTables.Keys)
            {
                var rows = Table(live, table);
                foreach (var node in p[table] as JsonArray ?? [])
                {
                    if (node is not JsonObject row)
                        continue;
                    var key = RowKey(table, row);
                    if (row["del"]?.GetValue<bool>() == true)
                        rows.Remove(key);
                    else
                        rows[key] = row.DeepClone();
                    last = Math.Max(last, Seq(row));
                    applied++;
                }
            }
            doc["lastSeq"] = last;
            doc["liveSavedAt"] = DateTime.UtcNow.ToString("yyyy-MM-ddTHH:mm:ss.fffZ");
            RpgStore(uid, doc);
            return RpgOk(new JsonObject { ["appliedCount"] = applied, ["lastSeq"] = last }, req.packetId);
        }
    }

    /// <summary>The game's reset: the run so far kept as the backup, then cleared (a soft reset keeps
    /// the endings reached).</summary>
    [HttpPost("Chapter10RPGResetSaveData")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGResetSaveData([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        var hard = req.parameters.Data?["isHardReset"]?.GetValue<bool>() == true;
        lock (RpgLock)
        {
            var doc = RpgLoad(uid);
            var live = Table(doc, "live");
            doc["backup"] = live.DeepClone();
            doc["autoSavedAt"] = doc["liveSavedAt"]?.DeepClone() ?? "";
            int deleted = 0;
            foreach (var table in RpgTables.Keys)
            {
                if (!hard && table == "endings")
                    continue;
                deleted += Table(live, table).Count;
                live[table] = new JsonObject();
            }
            RpgStore(uid, doc);
            _logger.LogInformation("Canto X run reset for uid {Uid} ({How}): {Rows} rows kept as the backup",
                uid, hard ? "hard" : "soft", deleted);
            return RpgOk(new JsonObject { ["deletedCount"] = deleted, ["lastSeq"] = doc["lastSeq"]?.DeepClone() ?? 0 }, req.packetId);
        }
    }

    [HttpPost("Chapter10RPGGetBackupInfo")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGGetBackupInfo([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        lock (RpgLock)
        {
            var doc = RpgLoad(uid);
            var live = Table(doc, "live");
            var backup = Table(doc, "backup");
            return RpgOk(new JsonObject
            {
                ["liveSavedAt"] = doc["liveSavedAt"]?.DeepClone() ?? "",
                ["autoSavedAt"] = doc["autoSavedAt"]?.DeepClone() ?? "",
                ["liveSave"] = Rows(live, "save"), ["liveCurrency"] = Rows(live, "currency"),
                ["liveQuests"] = Rows(live, "quests"), ["liveShops"] = Rows(live, "shops"),
                ["save"] = Rows(backup, "save"), ["currency"] = Rows(backup, "currency"),
                ["quests"] = Rows(backup, "quests"), ["shops"] = Rows(backup, "shops"),
            }, req.packetId);
        }
    }

    /// <summary>Back to the backup the last reset kept.</summary>
    [HttpPost("Chapter10RPGRestoreSaveData")]
    public ActionResult<HttpResponseFormat<RpgBody>> Chapter10RPGRestoreSaveData([FromBody] HttpRequestFormat<RpgBody> req)
    {
        var uid = HttpContext.GetUid();
        lock (RpgLock)
        {
            var doc = RpgLoad(uid);
            var backup = Table(doc, "backup");
            int restored = RpgTables.Keys.Sum(t => Table(backup, t).Count);
            if (restored > 0)
            {
                doc["live"] = backup.DeepClone();
                doc["liveSavedAt"] = doc["autoSavedAt"]?.DeepClone() ?? "";
                RpgStore(uid, doc);
            }
            return RpgOk(new JsonObject { ["restoredCount"] = restored, ["lastSeq"] = doc["lastSeq"]?.DeepClone() ?? 0 }, req.packetId);
        }
    }
}
