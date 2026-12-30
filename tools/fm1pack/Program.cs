// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Linux driver for sdk/Package.cs, standing in for Build.ps1's
// Add-Type + [FM1.Package]::Create call. Package.cs is compiled unchanged.
// Usage: fm1pack APP.bin RESOURCES_DIR OUTPUT.fwsc USER_BYTES PRODUCT
using System;
using System.IO;
using System.Linq;
using System.Text.Json;

static class Program {
    static int Main(string[] args) {
        if (args.Length != 5) { Console.Error.WriteLine("usage: fm1pack APP.bin RESOURCES OUTPUT USER_BYTES PRODUCT"); return 2; }
        byte[] app = File.ReadAllBytes(args[0]);
        var layout = FM1.Package.Create(app, args[1], args[2], int.Parse(args[3]), args[4]);
        Console.WriteLine(JsonSerializer.Serialize(layout.ToDictionary(p => p.Key, p => p.Value), new JsonSerializerOptions { WriteIndented = true }));
        return 0;
    }
}
