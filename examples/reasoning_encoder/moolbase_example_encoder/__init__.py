"""A pinned local sentence encoder for newly created reasoning graphs."""
from functools import lru_cache

MODEL = "sentence-transformers/all-MiniLM-L6-v2"
REVISION = "1110a243fdf4706b3f48f1d95db1a4f5529b4d41"
ENCODER_ID = f"{MODEL}@{REVISION}:mean256-l2"


@lru_cache(maxsize=1)
def _model():
    from transformers import AutoModel, AutoTokenizer

    tokenizer = AutoTokenizer.from_pretrained(MODEL, revision=REVISION)
    model = AutoModel.from_pretrained(MODEL, revision=REVISION).to("cpu").eval()
    return tokenizer, model


def encode(text):
    """Map one string to a normalized local embedding."""
    import torch

    tokenizer, model = _model()
    inputs = tokenizer([text], padding=True, truncation=True, max_length=256, return_tensors="pt")
    with torch.inference_mode():
        tokens = model(**inputs).last_hidden_state
        mask = inputs["attention_mask"].unsqueeze(-1)
        mean = (tokens * mask).sum(1) / mask.sum(1)
        return torch.nn.functional.normalize(mean, dim=1)[0].tolist()
