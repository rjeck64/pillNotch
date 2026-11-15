using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using PillNotch.Config;

namespace PillNotch.Services
{
    public sealed class TodoItemRecord
    {
        public string Id { get; set; } = Guid.NewGuid().ToString("N");
        public string Title { get; set; } = string.Empty;
        public bool IsDone { get; set; }
        public DateTimeOffset CreatedAt { get; set; } = DateTimeOffset.Now;
        public DateTimeOffset? CompletedAt { get; set; }
    }

    public sealed class TodoData
    {
        public List<TodoItemRecord> Items { get; set; } = new();
        public DateTimeOffset UpdatedAt { get; set; } = DateTimeOffset.Now;
    }

    public sealed class TodoService
    {
        private static readonly JsonSerializerOptions JsonOptions = new()
        {
            WriteIndented = true
        };

        private readonly string _storageDirectory;

        public TodoService(string? storageDirectory = null)
        {
            _storageDirectory = string.IsNullOrWhiteSpace(storageDirectory)
                ? NotchSettings.SettingsDirectory
                : storageDirectory;
        }

        public string TodoFilePath => Path.Combine(_storageDirectory, "todos.json");

        public TodoData Load()
        {
            try
            {
                if (File.Exists(TodoFilePath))
                {
                    var json = File.ReadAllText(TodoFilePath);
                    var data = JsonSerializer.Deserialize<TodoData>(json, JsonOptions);
                    if (data?.Items != null)
                    {
                        return data;
                    }
                }
            }
            catch
            {
                // Return empty list if storage file cannot be read.
            }

            return new TodoData();
        }

        public void Save(IEnumerable<TodoItemRecord> items)
        {
            try
            {
                Directory.CreateDirectory(_storageDirectory);
                var data = new TodoData
                {
                    Items = items
                        .Where(i => !string.IsNullOrWhiteSpace(i.Title))
                        .ToList(),
                    UpdatedAt = DateTimeOffset.Now
                };
                var json = JsonSerializer.Serialize(data, JsonOptions);
                File.WriteAllText(TodoFilePath, json);
            }
            catch
            {
                // Keep UI responsive on transient I/O errors.
            }
        }
    }
}
