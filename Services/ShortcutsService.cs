using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using PillNotch.Config;

namespace PillNotch.Services
{
    public sealed class ShortcutsData
    {
        public List<string> Paths { get; set; } = new();
        public DateTimeOffset UpdatedAt { get; set; } = DateTimeOffset.Now;
    }

    public sealed class ShortcutsService
    {
        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true
        };

        private readonly string _storageDirectory;

        public ShortcutsService(string? storageDirectory = null)
        {
            _storageDirectory = string.IsNullOrWhiteSpace(storageDirectory)
                ? NotchSettings.SettingsDirectory
                : storageDirectory;
        }

        public string ShortcutsFilePath => Path.Combine(_storageDirectory, "shortcuts.json");

        public ShortcutsData Load()
        {
            try
            {
                if (File.Exists(ShortcutsFilePath))
                {
                    var json = File.ReadAllText(ShortcutsFilePath);
                    var data = JsonSerializer.Deserialize<ShortcutsData>(json, JsonOptions);
                    if (data?.Paths != null)
                    {
                        return data;
                    }
                }
            }
            catch
            {
                // Return empty shortcuts list if storage file cannot be read.
            }

            return new ShortcutsData();
        }

        public void Save(IEnumerable<string> paths)
        {
            try
            {
                Directory.CreateDirectory(_storageDirectory);
                var data = new ShortcutsData
                {
                    Paths = paths
                        .Where(p => !string.IsNullOrWhiteSpace(p))
                        .Distinct(StringComparer.OrdinalIgnoreCase)
                        .ToList(),
                    UpdatedAt = DateTimeOffset.Now
                };
                var json = JsonSerializer.Serialize(data, JsonOptions);
                File.WriteAllText(ShortcutsFilePath, json);
            }
            catch
            {
                // Keep UI responsive on transient I/O errors.
            }
        }
    }
}
