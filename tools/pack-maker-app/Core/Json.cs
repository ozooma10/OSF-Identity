using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;
using System.Text;

namespace PackMaker.Core
{
    public enum JsonKind { Null, Bool, Number, String, Array, Object }

    /// <summary>
    /// Small strict JSON tree. Numbers keep their original text, so rewriting a preset
    /// changes only what was edited.
    /// </summary>
    public sealed class JsonNode
    {
        public JsonKind Kind;
        /// <summary>String value, or the original text of a number or bool.</summary>
        public string Text = "";
        public List<JsonNode> Items = new List<JsonNode>();
        public List<KeyValuePair<string, JsonNode>> Members = new List<KeyValuePair<string, JsonNode>>();

        public static JsonNode Of(string value) => new JsonNode { Kind = JsonKind.String, Text = value };
        public static JsonNode Of(bool value) => new JsonNode { Kind = JsonKind.Bool, Text = value ? "true" : "false" };
        public static JsonNode Number(double value) => new JsonNode { Kind = JsonKind.Number, Text = value.ToString("R", CultureInfo.InvariantCulture) };
        public static JsonNode NewObject() => new JsonNode { Kind = JsonKind.Object };

        public bool IsObject => Kind == JsonKind.Object;
        public bool IsArray => Kind == JsonKind.Array;
        public bool IsString => Kind == JsonKind.String;

        /// <summary>Last one wins on duplicate keys, like the plugin's parser.</summary>
        public JsonNode? this[string key]
        {
            get
            {
                for (int i = Members.Count - 1; i >= 0; i--)
                    if (Members[i].Key == key) return Members[i].Value;
                return null;
            }
        }

        public void Set(string key, JsonNode value)
        {
            var member = new KeyValuePair<string, JsonNode>(key, value);
            int at = Members.FindLastIndex(m => m.Key == key);
            if (at >= 0) Members[at] = member;
            else Members.Add(member);
        }

        public double AsDouble() => double.Parse(Text, NumberStyles.Float, CultureInfo.InvariantCulture);

        public bool TryDouble(out double value)
        {
            value = 0;
            return Kind == JsonKind.Number
                && double.TryParse(Text, NumberStyles.Float, CultureInfo.InvariantCulture, out value)
                && !double.IsNaN(value) && !double.IsInfinity(value);
        }

        public bool TryInteger(out long value)
        {
            value = 0;
            return Kind == JsonKind.Number && long.TryParse(Text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out value);
        }

        public string Write()
        {
            var sb = new StringBuilder();
            Write(sb, 0);
            return sb.Append('\n').ToString();
        }

        void Write(StringBuilder sb, int depth)
        {
            switch (Kind)
            {
                case JsonKind.Null: sb.Append("null"); break;
                case JsonKind.Bool:
                case JsonKind.Number: sb.Append(Text); break;
                case JsonKind.String: WriteString(sb, Text); break;
                case JsonKind.Array: WriteList(sb, depth, '[', ']', Items.Count, i => Items[i].Write(sb, depth + 1)); break;
                case JsonKind.Object:
                    WriteList(sb, depth, '{', '}', Members.Count, i =>
                    {
                        WriteString(sb, Members[i].Key);
                        sb.Append(": ");
                        Members[i].Value.Write(sb, depth + 1);
                    });
                    break;
            }
        }

        static void WriteList(StringBuilder sb, int depth, char open, char close, int count, Action<int> item)
        {
            sb.Append(open);
            for (int i = 0; i < count; i++)
            {
                sb.Append(i == 0 ? "\n" : ",\n").Append(' ', (depth + 1) * 2);
                item(i);
            }
            if (count > 0) sb.Append('\n').Append(' ', depth * 2);
            sb.Append(close);
        }

        static void WriteString(StringBuilder sb, string value)
        {
            sb.Append('"');
            foreach (char c in value)
            {
                if (c == '"' || c == '\\') sb.Append('\\').Append(c);
                else if (c < 0x20) sb.Append("\\u").Append(((int)c).ToString("x4"));
                else sb.Append(c);
            }
            sb.Append('"');
        }

        /// <exception cref="FormatException">The text isn't valid JSON.</exception>
        public static JsonNode Parse(string text)
        {
            var p = new Parser(text);
            var node = p.Value(0);
            p.End();
            return node;
        }

        sealed class Parser
        {
            readonly string s;
            int i;
            public Parser(string text) { s = text; }

            FormatException Bad(string what)
            {
                int line = 1 + s.Take(Math.Min(i, s.Length)).Count(c => c == '\n');
                return new FormatException($"{what} on line {line}");
            }

            void Space() { while (i < s.Length && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++; }

            public void End()
            {
                Space();
                if (i != s.Length) throw Bad("unexpected text after the end");
            }

            public JsonNode Value(int depth)
            {
                if (depth > 64) throw Bad("too many nested values");
                Space();
                if (i >= s.Length) throw Bad("the file ends too early");
                char c = s[i];
                if (c == '"') return Of(Str());
                if (c == '{' || c == '[') return List(depth, c == '{');
                foreach (var word in new[] { "true", "false", "null" })
                    if (string.CompareOrdinal(s, i, word, 0, word.Length) == 0)
                    {
                        i += word.Length;
                        return new JsonNode { Kind = word == "null" ? JsonKind.Null : JsonKind.Bool, Text = word };
                    }
                return Num();
            }

            JsonNode List(int depth, bool isObject)
            {
                char close = isObject ? '}' : ']';
                var node = new JsonNode { Kind = isObject ? JsonKind.Object : JsonKind.Array };
                i++;
                Space();
                if (i < s.Length && s[i] == close) { i++; return node; }
                while (true)
                {
                    if (isObject)
                    {
                        Space();
                        if (i >= s.Length || s[i] != '"') throw Bad("expected a name in quotes");
                        string key = Str();
                        Space();
                        if (i >= s.Length || s[i++] != ':') throw Bad("expected ':'");
                        node.Members.Add(new KeyValuePair<string, JsonNode>(key, Value(depth + 1)));
                    }
                    else node.Items.Add(Value(depth + 1));
                    Space();
                    if (i >= s.Length) throw Bad("the file ends too early");
                    if (s[i] == close) { i++; return node; }
                    if (s[i++] != ',') throw Bad("expected ','");
                }
            }

            JsonNode Num()
            {
                int start = i;
                if (s[i] == '-') i++;
                int first = i;
                Digits();
                if (i == first || (s[first] == '0' && i - first > 1)) throw Bad("unexpected character");
                if (i < s.Length && s[i] == '.') { i++; int f = i; Digits(); if (i == f) throw Bad("bad number"); }
                if (i < s.Length && (s[i] == 'e' || s[i] == 'E'))
                {
                    i++;
                    if (i < s.Length && (s[i] == '+' || s[i] == '-')) i++;
                    int e = i;
                    Digits();
                    if (i == e) throw Bad("bad number");
                }
                return new JsonNode { Kind = JsonKind.Number, Text = s.Substring(start, i - start) };
            }

            void Digits() { while (i < s.Length && s[i] >= '0' && s[i] <= '9') i++; }

            string Str()
            {
                var sb = new StringBuilder();
                i++;
                while (true)
                {
                    if (i >= s.Length) throw Bad("a quoted text never ends");
                    char c = s[i++];
                    if (c == '"') return sb.ToString();
                    if (c < 0x20) throw Bad("a quoted text contains a line break or control character");
                    if (c != '\\') { sb.Append(c); continue; }
                    char e = i < s.Length ? s[i++] : '\0';
                    int at = "\"\\/bfnrt".IndexOf(e);
                    if (at >= 0) sb.Append("\"\\/\b\f\n\r\t"[at]);
                    else if (e == 'u' && i + 4 <= s.Length && ushort.TryParse(s.Substring(i, 4), NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out ushort u)) { sb.Append((char)u); i += 4; }
                    else throw Bad("bad escape in a quoted text");
                }
            }
        }
    }
}
