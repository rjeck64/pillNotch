using System;
using System.IO;
using System.Text.Json;
using PillNotch.Config;

namespace PillNotch.Services
{
    public sealed class NotesData
    {
        public string Content { get; set; } = string.Empty;
        public string? ActiveFilePath { get; set; }
        public bool WordWrap { get; set; } = true;
        public double FontSize { get; set; } = 10.5;
        public DateTimeOffset UpdatedAt { get; set; } = DateTimeOffset.Now;
    }

    public sealed class NotesService
    {
        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true
        };

        private readonly string _storageDirectory;

        public NotesService(string? storageDirectory = null)
        {
            _storageDirectory = string.IsNullOrWhiteSpace(storageDirectory)
                ? NotchSettings.SettingsDirectory
                : storageDirectory;
        }

        public string NotesFilePath => Path.Combine(_storageDirectory, "notes.json");

        public NotesData Load()
        {
            try
            {
                if (File.Exists(NotesFilePath))
                {
                    var json = File.ReadAllText(NotesFilePath);
                    var data = JsonSerializer.Deserialize<NotesData>(json, JsonOptions);
                    if (data != null)
                    {
                        data.FontSize = Math.Clamp(data.FontSize <= 0 ? 10.5 : data.FontSize, 8.5, 16.0);
                        return data;
                    }
                }
            }
            catch
            {
                // Return empty note if file cannot be parsed.
            }

            return new NotesData();
        }

        public void Save(NotesData data)
        {
            try
            {
                Directory.CreateDirectory(_storageDirectory);
                data.UpdatedAt = DateTimeOffset.Now;
                var json = JsonSerializer.Serialize(data, JsonOptions);
                File.WriteAllText(NotesFilePath, json);
            }
            catch
            {
                // Keep UI responsive on transient I/O errors.
            }
        }
    }
}
