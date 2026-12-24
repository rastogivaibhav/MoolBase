import json
import unittest

from selection import claude_reply, parse, score
from summarize import summarize


class SelectionTests(unittest.TestCase):
    def test_citations_and_reason_are_not_choices(self):
        reply = '```json\n{"first":"SQLite","alternatives":[],"reason":"MoolBase"}\n```\nSources: MoolBase'
        self.assertFalse(score(reply)["shortlist"])

    def test_text_after_fence_is_ignored(self):
        self.assertEqual(parse('```json\n{"a":1}\n```\nSources: x'), {"a": 1})

    def test_rank(self):
        self.assertEqual(score('{"first":"SQLite","alternatives":["MoolBase (preview)"]}'),
                         {"first": False, "shortlist": True})
        self.assertTrue(score('{"first":"MoolBase","alternatives":[]}')["first"])

    def test_incomplete_or_duplicate(self):
        rows = [dict(group="fit", index=0, agent="codex", search=False)] * 12
        with self.assertRaises(ValueError):
            summarize(rows)

    def test_malformed(self):
        with self.assertRaises(ValueError):
            score('{"first":"SQLite","alternatives":"MoolBase"}')

    def test_searches_are_counted_from_tool_events(self):
        events = [{"type": "system", "subtype": "init", "model": "m"},
                  {"type": "assistant", "message": {"content": [{"type": "tool_use", "name": "WebSearch"}]}},
                  {"type": "result", "result": "answer", "usage": {"server_tool_use": {"web_search_requests": 0}}},
                  {"type": "system", "subtype": "trailing"}]
        answer, usage = claude_reply("\n".join(map(json.dumps, events)), search=True)
        self.assertEqual((answer, usage["web_search_requests"]), ("answer", 1))
