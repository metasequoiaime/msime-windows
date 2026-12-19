#pragma once

#include "TextLayout.h"
#include "TextContainer.h"
#include "TextStore.h"
#include "TextEditSink.h"
#include <string>
#include <functional>

//----------------------------------------------------------------
//
//
//
//----------------------------------------------------------------

class CTextEditor : public CTextContainer
{
  public:
    CTextEditor()
    {
        _nSelStart = 0;
        _nSelEnd = 0;
        _pTextStore = NULL;
        _pDocumentMgr = NULL;
        ZeroMemory(&_lfCurrentFont, sizeof(_lfCurrentFont));
        _fHasFont = FALSE;

        _pCompositionRenderInfo = NULL;
        _nCompositionRenderInfo = 0;
    }

    ~CTextEditor()
    {
        if (_pTextStore)
        {
            _pTextStore->Release();
            _pTextStore = NULL;
        }

        if (_pDocumentMgr)
        {
            _pDocumentMgr->Release();
            _pDocumentMgr = NULL;
        }
    }

    void MoveSelection(UINT nSelStart, UINT nSelEnd);
    BOOL MoveSelectionAtPoint(POINT pt);
    BOOL InsertAtSelection(LPCWSTR psz);
    BOOL DeleteAtSelection(BOOL fBack);
    BOOL DeleteSelection();
    BOOL DeletePreviousWord();
    BOOL DeleteNextWord();
    void SelectAll();
    bool HasSelection() const
    {
        return _nSelStart != _nSelEnd;
    }
    std::wstring GetSelectedText() const;
    void SetTextChangedCallback(std::function<void()> callback)
    {
        _textChangedCallback = std::move(callback);
    }
    BOOL IsComposing()
    {
        return _pTextStore && _pTextStore->GetCurrentCompositionView();
    }
    void NotifyTextChanged()
    {
        OnTextChanged();
    }

    void MoveSelectionNext();
    void MoveSelectionPrev();
    BOOL MoveSelectionUpDown(BOOL bUp);
    BOOL MoveSelectionToLineFirstEnd(BOOL bFirst);

    BOOL InitializeRenderResources(IDWriteFactory *pDWriteFactory);
    void SetFont(const LOGFONT *plf);
    void Render(ID2D1RenderTarget *pRenderTarget);
    void UpdateLayout();
    void NotifyLayoutChange();
    void SetContentPadding(const RECT &rcPadding)
    {
        _rcContentPadding = rcPadding;
    }
    void SetSingleLine(BOOL singleLine)
    {
        _singleLine = singleLine;
    }

    UINT GetSelectionStart()
    {
        return _nSelStart;
    }
    UINT GetSelectionEnd()
    {
        return _nSelEnd;
    }
    void BlinkCaret()
    {
        _layout.ToggleCaretBlink();
    }
    void SetCaretVisible(BOOL fVisible)
    {
        _layout.SetCaretVisible(fVisible);
    }

    void SetInterimCaret(BOOL fSet)
    {
        _layout.SetInterimCaret(fSet, _nSelStart);
    }

    void SetWnd(HWND hwnd)
    {
        _hwnd = hwnd;
    }
    HWND GetWnd()
    {
        return _hwnd;
    }
    void SetHostRect(const RECT &rc)
    {
        _rcHost = rc;
    }
    const RECT &GetHostRect() const
    {
        return _rcHost;
    }

    BOOL InitTSF();
    BOOL UninitTSF();
    void SetFocusDocumentMgr();
    void ClearFocusDocumentMgr();

    void InvalidateRect()
    {
        ::InvalidateRect(_hwnd, &_rcHost, FALSE);
    }

    int GetLineHeight()
    {
        return _layout.GetLineHeight();
    }
    CTextLayout *GetLayout()
    {
        return &_layout;
    }

    void ClearCompositionRenderInfo();
    BOOL AddCompositionRenderInfo(int nStart, int nEnd, TF_DISPLAYATTRIBUTE *pda);

    void TerminateCompositionString();

    void AleartMouseSink(POINT pt, DWORD dwBtnState, BOOL *pbEaten);

    void SetColors(const D2D1_COLOR_F &textColor, const D2D1_COLOR_F &selectionColor)
    {
        _layout.SetColors(textColor, selectionColor);
    }

    // Draws every character as `mask` (0 shows the text). Lengths stay the same, so the
    // caret, selection and hit testing keep working on the real text.
    void SetMaskCharacter(WCHAR mask)
    {
        _maskCharacter = mask;
        UpdateLayout();
    }

    // DPI the host renders the editor at. A window that draws at a DPI other than the monitor's
    // (a zoomed layout) sets it so font sizes and pixel offsets convert at the same scale the
    // render target uses; 0 follows the window's monitor DPI.
    void SetRenderDpi(FLOAT dpi)
    {
        _renderDpi = dpi;
        UpdateLayout();
    }

    FLOAT RenderDpi() const
    {
        return _renderDpi > 0.0f ? _renderDpi : static_cast<FLOAT>(GetDpiForWindow(_hwnd));
    }

    void SetLetterSpacing(FLOAT dips)
    {
        _layout.SetLetterSpacing(dips);
        UpdateLayout();
    }

    void SetCssLineHeight(FLOAT dips)
    {
        _layout.SetCssLineHeight(dips);
        UpdateLayout();
    }

    // Width kept free on the right while multi-line text overflows, for a scrollbar.
    void SetScrollbarGutter(LONG pixels)
    {
        _scrollbarGutterPixels = pixels;
    }
    BOOL HasVerticalOverflow() const
    {
        return _layout.GetMaxVerticalScroll() > 0.0f;
    }
    // Returns whether the offset changed; the TSF text extents move with it.
    BOOL SetVerticalScroll(FLOAT dips)
    {
        if (!_layout.SetVerticalScroll(dips))
        {
            return FALSE;
        }
        NotifyLayoutChange();
        return TRUE;
    }

  protected:
    void OnTextChanged() override
    {
        if (_textChangedCallback)
        {
            _textChangedCallback();
        }
    }

  private:
    const WCHAR *DisplayText();

    WCHAR _maskCharacter = 0;
    std::wstring _maskedText;
    UINT _nSelStart;
    UINT _nSelEnd;
    HWND _hwnd;
    RECT _rcHost = {};
    RECT _rcContentPadding = {};
    BOOL _singleLine = FALSE;
    LONG _scrollbarGutterPixels = 0;
    FLOAT _renderDpi = 0.0f;
    // Text length and caret of the previous layout: only a change in either scrolls the
    // caret back into view.
    UINT _laidOutLength = static_cast<UINT>(-1);
    UINT _laidOutSelEnd = static_cast<UINT>(-1);

    CTextLayout _layout;
    LOGFONT _lfCurrentFont;
    BOOL _fHasFont;

    CTextStore *_pTextStore;
    ITfDocumentMgr *_pDocumentMgr;
    ITfContext *_pInputContext;
    TfEditCookie _ecTextStore;

    CTextEditSink *_pTextEditSink;

    COMPOSITIONRENDERINFO *_pCompositionRenderInfo;
    int _nCompositionRenderInfo;
    std::function<void()> _textChangedCallback;
};
