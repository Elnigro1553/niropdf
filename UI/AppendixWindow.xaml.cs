using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using LectorPdf.Core.Pdf;
using LectorPdf.Core.Viewer;

namespace LectorPdf.UI;

/// <summary>
/// Ventana flotante ligera para consultar apéndices sin perder la página actual del lector principal.
/// Comparte la misma sesión de PDFium sin duplicar memoria.
/// </summary>
public partial class AppendixWindow : Window
{
    private const double MinZoom = 0.25;
    private const double MaxZoom = 4.0;
    private const double ZoomStepFactor = 1.15;
    private const double PageMarginDip = 36.0;

    private readonly PdfDocumentSession _session;
    private int _currentPageIndex;
    private double _zoom = 1.0;
    private bool _fitWidth = true;
    private bool _isSyncingSelector;

    private readonly DispatcherTimer _resizeDebounceTimer;

    public AppendixWindow(PdfDocumentSession session, IReadOnlyList<AppendixEntry> appendices, AppendixEntry initialAppendix)
    {
        InitializeComponent();

        Rect workArea = SystemParameters.WorkArea;
        Width = Math.Min(540, Math.Max(MinWidth, workArea.Width * 0.45));
        Height = Math.Min(640, Math.Max(MinHeight, workArea.Height * 0.82));
        Left = workArea.Left + Math.Max(0, (workArea.Width - Width) / 2.0);
        Top = workArea.Top + Math.Max(0, (workArea.Height - Height) / 2.0);

        _session = session;
        TotalPagesText.Text = $"/ {_session.PageCount}";

        _resizeDebounceTimer = new DispatcherTimer
        {
            Interval = TimeSpan.FromMilliseconds(80)
        };
        _resizeDebounceTimer.Tick += (_, _) =>
        {
            _resizeDebounceTimer.Stop();
            if (_fitWidth)
                RenderCurrentPage();
        };

        UpdateAppendices(appendices, initialAppendix);

        Loaded += (_, _) =>
        {
            RenderCurrentPage();
            PageScrollViewer.ScrollToTop();
        };
    }

    public void UpdateAppendices(IReadOnlyList<AppendixEntry> appendices, AppendixEntry? selectAppendix = null)
    {
        _isSyncingSelector = true;
        AppendixSelector.ItemsSource = appendices.ToList();

        AppendixEntry? target = selectAppendix
            ?? appendices.FirstOrDefault(a => a.StartPageIndex == _currentPageIndex)
            ?? appendices.FirstOrDefault();

        if (target is not null)
        {
            AppendixSelector.SelectedItem = target;
            _currentPageIndex = Math.Clamp(target.StartPageIndex, 0, _session.PageCount - 1);
            Title = $"{target.Name} — {_session.FileName}";
        }

        _isSyncingSelector = false;

        if (IsLoaded)
        {
            RenderCurrentPage();
            PageScrollViewer.ScrollToTop();
        }
    }

    private void GoToPage(int pageIndex, bool scrollToBottom = false)
    {
        int clamped = Math.Clamp(pageIndex, 0, _session.PageCount - 1);
        if (clamped == _currentPageIndex && PageImage.Source is not null)
        {
            PageNumberBox.Text = (_currentPageIndex + 1).ToString();
            return;
        }

        _currentPageIndex = clamped;
        RenderCurrentPage();

        if (scrollToBottom)
        {
            PageScrollViewer.UpdateLayout();
            PageScrollViewer.ScrollToBottom();
        }
        else
        {
            PageScrollViewer.ScrollToTop();
        }
    }

    public void RefreshTheme()
    {
        if (IsLoaded)
            RenderCurrentPage();
    }

    private void RenderCurrentPage()
    {
        double effectiveZoom = ComputeEffectiveZoom();
        _zoom = effectiveZoom;

        DpiScale dpi = VisualTreeHelper.GetDpi(this);
        PageImage.Source = _session.RenderPage(_currentPageIndex, effectiveZoom, dpi.DpiScaleX, 0, ThemeManager.CurrentTheme);

        PageNumberBox.Text = (_currentPageIndex + 1).ToString();
        ZoomPercentText.Text = _fitWidth ? $"Ancho ({effectiveZoom * 100:0}%)" : $"{effectiveZoom * 100:0}%";

        PrevPageButton.IsEnabled = _currentPageIndex > 0;
        NextPageButton.IsEnabled = _currentPageIndex < _session.PageCount - 1;

        UpdateButtonStyles();
    }

    private double ComputeEffectiveZoom()
    {
        if (!_fitWidth)
            return Math.Clamp(_zoom, MinZoom, MaxZoom);

        double viewportW = PageScrollViewer.ViewportWidth > 0
            ? PageScrollViewer.ViewportWidth
            : PageScrollViewer.ActualWidth;

        if (viewportW <= PageMarginDip)
            return 1.0;

        var (widthPts, _) = _session.GetPageSize(_currentPageIndex);
        double pageWidthDip = widthPts * (96.0 / 72.0);
        double availableW = Math.Max(100.0, viewportW - PageMarginDip);

        return Math.Clamp(availableW / pageWidthDip, MinZoom, MaxZoom);
    }

    private void UpdateButtonStyles()
    {
        Style normalStyle = (Style)FindResource("ToolbarButtonStyle");
        Style activeStyle = (Style)FindResource("ToolbarActiveButtonStyle");

        FitWidthButton.Style = _fitWidth ? activeStyle : normalStyle;
        PinButton.Style = Topmost ? activeStyle : normalStyle;
    }

    private void AppendixSelector_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_isSyncingSelector)
            return;

        if (AppendixSelector.SelectedItem is AppendixEntry entry)
        {
            Title = $"{entry.Name} — {_session.FileName}";
            GoToPage(entry.StartPageIndex);
        }
    }

    private void PrevPageButton_Click(object sender, RoutedEventArgs e) => GoToPage(_currentPageIndex - 1);
    private void NextPageButton_Click(object sender, RoutedEventArgs e) => GoToPage(_currentPageIndex + 1);

    private void ZoomInButton_Click(object sender, RoutedEventArgs e)
    {
        _fitWidth = false;
        _zoom = Math.Clamp(_zoom * ZoomStepFactor, MinZoom, MaxZoom);
        RenderCurrentPage();
    }

    private void ZoomOutButton_Click(object sender, RoutedEventArgs e)
    {
        _fitWidth = false;
        _zoom = Math.Clamp(_zoom / ZoomStepFactor, MinZoom, MaxZoom);
        RenderCurrentPage();
    }

    private void FitWidthButton_Click(object sender, RoutedEventArgs e)
    {
        _fitWidth = true;
        RenderCurrentPage();
    }

    private void PinButton_Click(object sender, RoutedEventArgs e)
    {
        Topmost = !Topmost;
        UpdateButtonStyles();
    }

    private void PageNumberBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            if (int.TryParse(PageNumberBox.Text.Trim(), out int requestedPage))
                GoToPage(requestedPage - 1);
            else
                PageNumberBox.Text = (_currentPageIndex + 1).ToString();

            Keyboard.ClearFocus();
            e.Handled = true;
        }
        else if (e.Key == Key.Escape)
        {
            PageNumberBox.Text = (_currentPageIndex + 1).ToString();
            Keyboard.ClearFocus();
            e.Handled = true;
        }
    }

    private void PageNumberBox_LostFocus(object sender, RoutedEventArgs e)
    {
        PageNumberBox.Text = (_currentPageIndex + 1).ToString();
    }

    private void Window_PreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape && !PageNumberBox.IsKeyboardFocused)
        {
            Close();
            e.Handled = true;
            return;
        }

        if (Keyboard.Modifiers == ModifierKeys.Control)
        {
            if (e.Key is Key.Add or Key.OemPlus)
            {
                ZoomInButton_Click(sender, e);
                e.Handled = true;
                return;
            }
            if (e.Key is Key.Subtract or Key.OemMinus)
            {
                ZoomOutButton_Click(sender, e);
                e.Handled = true;
                return;
            }
        }

        if (PageNumberBox.IsKeyboardFocused)
            return;

        switch (e.Key)
        {
            case Key.PageDown:
            case Key.Right:
                GoToPage(_currentPageIndex + 1);
                e.Handled = true;
                break;
            case Key.PageUp:
            case Key.Left:
                GoToPage(_currentPageIndex - 1);
                e.Handled = true;
                break;
        }
    }

    private void PageScrollViewer_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
    {
        if (Keyboard.Modifiers == ModifierKeys.Control)
        {
            _fitWidth = false;
            double factor = e.Delta > 0 ? ZoomStepFactor : 1.0 / ZoomStepFactor;
            _zoom = Math.Clamp(_zoom * factor, MinZoom, MaxZoom);
            RenderCurrentPage();
            e.Handled = true;
            return;
        }

        if (e.Delta < 0 && PageScrollViewer.VerticalOffset >= PageScrollViewer.ScrollableHeight - 1.0)
        {
            if (_currentPageIndex < _session.PageCount - 1)
            {
                GoToPage(_currentPageIndex + 1, scrollToBottom: false);
                e.Handled = true;
            }
        }
        else if (e.Delta > 0 && PageScrollViewer.VerticalOffset <= 1.0)
        {
            if (_currentPageIndex > 0)
            {
                GoToPage(_currentPageIndex - 1, scrollToBottom: true);
                e.Handled = true;
            }
        }
    }

    private void PageScrollViewer_PreviewMouseDown(object sender, MouseButtonEventArgs e)
    {
        if (PageNumberBox.IsKeyboardFocused)
            Keyboard.ClearFocus();
    }

    private void PageScrollViewer_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (!_fitWidth)
            return;

        _resizeDebounceTimer.Stop();
        _resizeDebounceTimer.Start();
    }

    protected override void OnClosed(EventArgs e)
    {
        _resizeDebounceTimer.Stop();
        base.OnClosed(e);
    }
}
