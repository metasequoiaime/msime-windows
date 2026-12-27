import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
from fixture_source import extract_body

modes = Path(sys.argv[1]).read_text(encoding='utf-8-sig')
composition = Path(sys.argv[2]).read_text(encoding='utf-8-sig')
handler, sink, window_proc = (Path(path).read_text(encoding='utf-8-sig') for path in sys.argv[3:6])


def between(source, start, end):
    begin = source.index(start)
    return source[begin:source.index(end, begin)]


parts = []
for source, signature, marker in (
    (modes, 'const WCHAR *Engine::GetPunctuation(WCHAR wch)', 'CCompositionProcessorEngine::GetPunctuation('),
    (modes, 'bool Engine::NestDepthNeedsContext(WCHAR wch)', 'CCompositionProcessorEngine::NestDepthNeedsContext('),
    (modes, 'void Engine::FollowNestContext(const void *field, std::optional<std::wstring_view> textBefore, '
     'bool unreadable)', 'CCompositionProcessorEngine::FollowNestContext('),
    (composition, 'int Service::_GetPrecedingDocumentChars(TfEditCookie ec, ITfContext *pContext, WCHAR *buffer, '
     'int count, bool *readable)', 'CMetasequoiaIME::_GetPrecedingDocumentChars('),
    (composition, 'void Service::_PrepareNestPunctuation(ITfContext *pContext, WCHAR wch, const TfEditCookie *ec, '
     'std::wstring_view pending)', 'CMetasequoiaIME::_PrepareNestPunctuation('),
):
    parts.append(signature + '\n' + extract_body(source, marker))

pure = extract_body(handler, 'if (!hasPrefetchedPunctuationText && punctuationStr.empty() && code != VK_DECIMAL)')
# The marker ends on the closing brace before the else block that resolves a candidate's punctuation.
highlighted = extract_body(handler, "candidate + (code == VK_DECIMAL ? L'.' : wch);\n                }")
verbatim = extract_body(handler, 'else if (prefetchedVerbatim && hasPrefetchedPunctuationText)')
prefetch = between(sink, 'else if (_pCompositionProcessorEngine->NestDepthNeedsContext(wch))',
                   '_PostAsyncKeyRequest(WM_AsyncPunctuationCommit')
reply_route = between(window_proc, 'const bool verbatim = reply.msgType',
                      'std::wstring commitText = std::move(reply.text);')

parts.append(f'''std::wstring CallSites::Pure(ITfContext *pContext, WCHAR wch)
{{
    const TfEditCookie ec = 0;
    std::wstring punctuationStr;
    {pure}
    return punctuationStr;
}}

std::wstring CallSites::Highlighted(ITfContext *pContext, WCHAR wch, std::wstring candidate)
{{
    const TfEditCookie ec = 0;
    const WCHAR preceding = 0;
    std::wstring punctuationStr;
    {highlighted}
    return punctuationStr;
}}

std::wstring CallSites::Verbatim(ITfContext *pContext, WCHAR wch, std::wstring pendingPunctuationCommitText)
{{
    const TfEditCookie ec = 0;
    const UINT code = 0;
    Engine *pCompositionProcessorEngine = &engine;
    std::wstring punctuationStr, verbatimCandidateText;
    {verbatim}
    return punctuationStr;
}}

std::wstring CallSites::Prefetch(ITfContext *pContext, WCHAR wch)
{{
    std::wstring punctuationCommitText;
    if (false)
    {{
    }}
    {prefetch}
    return punctuationCommitText;
}}

void CallSites::Reply(WCHAR wch, Global::DataFromServerMsgType msgType, std::wstring text)
{{
    struct
    {{
        Global::DataFromServerMsgType msgType;
        std::wstring text;
    }} reply{{msgType, std::move(text)}};
    struct
    {{
        int requestId, focusToken, compositionEpoch, deferredReplayToken;
    }} request{{}};
    const UINT code = 0;
    CallSites *pIME = this;
    do
    {{
        {reply_route}
    }} while (false);
}}''')

Path(sys.argv[6]).write_text('\n\n'.join(parts) + '\n', encoding='utf-8')
