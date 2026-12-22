using System.Diagnostics;
using System.IO;
using System.Runtime;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using LectorPdf.Core.Pdf;
using LectorPdf.Core.Viewer;
using LectorPdf.UI;
using Microsoft.Win32;

namespace LectorPdf;

public partial class MainWindow : Window
{
    private const double MinZoom = 0.25;
    private const double MaxZoom = 5.0;
    private const double ZoomStepFactor = 1.15;
    private const double PageMarginDip = 52.0;
    private const double DefaultSidebarWidth = 240.0;
    private const int MaxCachedThumbnails = 32;

    private readonly List<DocumentTabState> _tabs = [];
    private DocumentTabState? _activeTab;

    private PdfDocumentSession? _session;
    private int _currentPageIndex;
    private double _zoom = 1.0;
    private ZoomMode _zoomMode = ZoomMode.FitWidth;
    private int _rotationSteps; // 0 = 0°, 1 = 90°, 2 = 180°, 3 = 270°

    private bool _isSidebarVisible;
    private double _lastSidebarWidth = DefaultSidebarWidth;
    private List<ThumbnailItem> _thumbnailItems = [];
    private bool _isSyncingThumbnailSelection;

    private List<AppendixEntry> _appendices = [];
    private AppendixWindow? _appendixWindow;

    private List<PdfSearchMatch> _searchMatches = [];
    private int _activeMatchIndex = -1;
    private bool _searchMatchCase;
    private string _lastExecutedQuery = string.Empty;
    private CancellationTokenSource? _searchCts;

    private bool _isFullscreen;
    private WindowState _preFullscreenState;
    private WindowStyle _preFullscreenStyle;
    private ResizeMode _preFullscreenResizeMode;
    private bool _preFullscreenSidebarVisible;

    private bool _isSelectingText;
    private Point _mouseDownPos;
    private int _selectionAnchorChar = -1;
    private int _selectionStartChar = -1;
    private int _selectionCharCount;
    private PdfLinkTarget? _pendingLinkTarget;
    private long _lastHoverCheckTick;

    private readonly DispatcherTimer _resizeDebounceTimer;
    private readonly DispatcherTimer _saveHistoryTimer;
    private readonly DispatcherTimer _searchDebounceTimer;
    private readonly DispatcherTimer _sessionTimer;

    private List<ReadingSessionPlan> _readingSessions = [];
    private ReadingSessionPlan? _activeReadingSession;
    private bool _isSessionTimerRunning;
    private int _unsavedSessionSeconds;
    private string? _lastRecentFilePath;

    public MainWindow(string? initialFilePath = null)
    {
        InitializeComponent();

        // Ajustar tamaño y posición iniciales al área útil del monitor (evita cortar botones en 1600x900 / 1366x768 con HiDPI)
        Rect workArea = SystemParameters.WorkArea;
        Width = Math.Min(1080, Math.Max(MinWidth, workArea.Width * 0.88));
        Height = Math.Min(720, Math.Max(MinHeight, workArea.Height * 0.88));
        Left = workArea.Left + Math.Max(0, (workArea.Width - Width) / 2.0);
        Top = workArea.Top + Math.Max(0, (workArea.Height - Height) / 2.0);

        _resizeDebounceTimer = new DispatcherTimer
        {
            Interval = TimeSpan.FromMilliseconds(80)
        };
        _resizeDebounceTimer.Tick += (_, _) =>
        {
            _resizeDebounceTimer.Stop();
            if (_session is not null && _zoomMode != ZoomMode.Manual)
            {
                RenderCurrentPage();
            }
        };

        _saveHistoryTimer = new DispatcherTimer
        {
            Interval = TimeSpan.FromMilliseconds(500)
        };
        _saveHistoryTimer.Tick += (_, _) =>
        {
            _saveHistoryTimer.Stop();
            SaveCurrentReadingState();
        };

        _searchDebounceTimer = new DispatcherTimer
        {
            Interval = TimeSpan.FromMilliseconds(260)
        };
        _searchDebounceTimer.Tick += (_, _) =>
        {
            _searchDebounceTimer.Stop();
            ExecuteSearch();
        };

        _readingSessions = ReadingSessionStore.Load();

        _sessionTimer = new DispatcherTimer
        {
            Interval = TimeSpan.FromSeconds(1)
        };
        _sessionTimer.Tick += SessionTimer_Tick;

        AppVersionText.Text = $"v{UpdateChecker.GetCurrentVersion().ToString(3)}";
        ThemeButtonText.Text = ThemeManager.GetThemeButtonLabel(ThemeManager.CurrentTheme);
        RefreshRecentFiles();
        RefreshSessionsUI();
        RebuildTabStrip();

        if (!string.IsNullOrWhiteSpace(initialFilePath))
        {
            Loaded += (_, _) => OpenDocument(initialFilePath);
        }
    }

    private void OpenButton_Click(object sender, RoutedEventArgs e)
    {
        OpenFileDialog dialog = new()
        {
            Title = "Abrir documento PDF",
            Filter = "Documentos PDF (*.pdf)|*.pdf|Todos los archivos (*.*)|*.*",
            CheckFileExists = true
        };

        if (dialog.ShowDialog(this) == true)
        {
            OpenDocument(dialog.FileName);
        }
    }

    private void OpenDocument(string filePath)
    {
        try
        {
            string fullPath = System.IO.Path.GetFullPath(filePath);

            // Si el PDF ya está abierto en otra pestaña, cambiamos a ella sin duplicar memoria
            DocumentTabState? existingTab = _tabs.FirstOrDefault(t =>
                string.Equals(System.IO.Path.GetFullPath(t.FilePath), fullPath, StringComparison.OrdinalIgnoreCase));
            if (existingTab is not null)
            {
                SwitchToTab(existingTab);
                return;
            }

            PdfDocumentSession newSession = PdfDocumentSession.Open(fullPath);
            var tab = new DocumentTabState(newSession);

            ReadingHistoryEntry? saved = ReadingHistoryStore.GetEntry(newSession.FilePath);
            if (saved is not null)
            {
                tab.CurrentPageIndex = Math.Clamp(saved.LastPageIndex, 0, newSession.PageCount - 1);
                tab.ZoomMode = saved.ZoomMode;
                tab.Zoom = Math.Clamp(saved.Zoom, MinZoom, MaxZoom);
                tab.RotationSteps = ((saved.RotationSteps % 4) + 4) % 4;
            }

            tab.Bookmarks = newSession.GetBookmarks();
            tab.ThumbnailItems = Enumerable.Range(0, newSession.PageCount)
                .Select(i => new ThumbnailItem(i))
                .ToList();
            tab.Appendices = AppendixStore.LoadForDocument(newSession.FilePath)
                .Where(a => a.StartPageIndex >= 0 && a.StartPageIndex < newSession.PageCount)
                .ToList();

            _tabs.Add(tab);
            SwitchToTab(tab, isNewTab: true);
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                this,
                $"No se pudo abrir el archivo:\n{ex.Message}",
                "Error al abrir PDF",
                MessageBoxButton.OK,
                MessageBoxImage.Warning);
            StatusText.Text = "Error al abrir el documento.";
        }
    }

    private void SaveActiveTabRuntimeState()
    {
        if (_activeTab is null)
            return;

        _activeTab.CurrentPageIndex = _currentPageIndex;
        _activeTab.Zoom = _zoom;
        _activeTab.ZoomMode = _zoomMode;
        _activeTab.RotationSteps = _rotationSteps;
        _activeTab.Appendices = _appendices;
        _activeTab.ScrollVerticalOffset = PageScrollViewer.VerticalOffset;
        _activeTab.ScrollHorizontalOffset = PageScrollViewer.HorizontalOffset;
        SaveCurrentReadingState();
    }

    private void SwitchToTab(DocumentTabState? tab, bool isNewTab = false, bool force = false)
    {
        if (!force && ReferenceEquals(_activeTab, tab) && !isNewTab)
            return;

        DocumentTabState? previousTab = _activeTab;
        SaveActiveTabRuntimeState();
        ClearTextSelection();
        CloseSearchBar();
        CloseAppendixWindow();

        // Hibernar la pestaña saliente (libera el handle nativo de PDFium y el caché de miniaturas)
        if (previousTab is not null && !ReferenceEquals(previousTab, tab))
        {
            previousTab.Hibernate();
            TrimManagedMemory();
        }

        _activeTab = tab;

        if (tab is null)
        {
            _session = null;
            _appendices = [];
            _thumbnailItems = [];

            BookmarksTree.ItemsSource = null;
            ThumbnailsList.ItemsSource = null;
            PageImage.Source = null;

            SetSidebarVisibility(false);
            PageScrollViewer.Visibility = Visibility.Collapsed;
            EmptyStatePanel.Visibility = Visibility.Visible;

            Title = "NiroPDF";
            DocumentTitleText.Text = "Inicio";
            PageNumberBox.Text = string.Empty;
            TotalPagesText.Text = "/ 0";
            ZoomPercentText.Text = "100%";
            PageInfoText.Text = string.Empty;
            StatusText.Text = "Listo — Pulsa Ctrl+O o arrastra uno o varios PDFs a esta ventana";

            UpdateControlsState();
            RefreshRecentFiles();
            RefreshSessionsUI();
            RebuildTabStrip();
            return;
        }

        // Reabrir el documento en PDFium si la pestaña estaba hibernada
        try
        {
            _session = tab.EnsureOpen();
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                this,
                $"No se pudo reabrir el archivo:\n{ex.Message}",
                "Error al reactivar pestaña",
                MessageBoxButton.OK,
                MessageBoxImage.Warning);
            CloseTab(tab);
            return;
        }

        _currentPageIndex = tab.CurrentPageIndex;
        _zoom = tab.Zoom;
        _zoomMode = tab.ZoomMode;
        _rotationSteps = tab.RotationSteps;
        _appendices = tab.Appendices;
        _thumbnailItems = tab.ThumbnailItems;

        Title = $"{_session.FileName} — NiroPDF";
        DocumentTitleText.Text = _session.FileName;
        TotalPagesText.Text = $"/ {_session.PageCount}";
        EmptyStatePanel.Visibility = Visibility.Collapsed;
        PageScrollViewer.Visibility = Visibility.Visible;

        // Cargar índice y miniaturas propios de esta pestaña
        BookmarksTree.ItemsSource = tab.Bookmarks;
        bool hasBookmarks = tab.Bookmarks.Count > 0;
        NoBookmarksText.Visibility = hasBookmarks ? Visibility.Collapsed : Visibility.Visible;

        _isSyncingThumbnailSelection = true;
        ThumbnailsList.ItemsSource = tab.ThumbnailItems;
        ThumbnailsList.SelectedIndex = Math.Clamp(_currentPageIndex, 0, Math.Max(0, tab.ThumbnailItems.Count - 1));
        _isSyncingThumbnailSelection = false;

        if (isNewTab)
        {
            SidebarTabs.SelectedIndex = hasBookmarks ? 0 : 1;
            if (!_isFullscreen)
                SetSidebarVisibility(true);
        }

        if (_isSidebarVisible && SidebarTabs.SelectedIndex == 1)
        {
            RequestThumbnailsAroundPage(tab, _currentPageIndex);
        }

        UpdateControlsState();
        SaveCurrentReadingState();
        RebuildTabStrip();

        double targetV = isNewTab ? 0 : tab.ScrollVerticalOffset;
        double targetH = isNewTab ? 0 : tab.ScrollHorizontalOffset;

        Dispatcher.InvokeAsync(() =>
        {
            if (!ReferenceEquals(_activeTab, tab))
                return;

            RenderCurrentPage();
            SyncThumbnailSelection();
            PageScrollViewer.ScrollToVerticalOffset(targetV);
            PageScrollViewer.ScrollToHorizontalOffset(targetH);
        }, DispatcherPriority.Loaded);
    }

    private void CloseTab(DocumentTabState tab)
    {
        int index = _tabs.IndexOf(tab);
        if (index < 0)
            return;

        if (ReferenceEquals(_activeTab, tab))
        {
            SaveActiveTabRuntimeState();
            _saveHistoryTimer.Stop();
            ClearTextSelection();
            CloseSearchBar();
            CloseAppendixWindow();
        }

        _tabs.RemoveAt(index);

        if (ReferenceEquals(_activeTab, tab))
        {
            _activeTab = null;
            _session = null;

            DocumentTabState? nextTab = _tabs.Count > 0
                ? _tabs[Math.Min(index, _tabs.Count - 1)]
                : null;

            tab.Dispose();
            SwitchToTab(nextTab, force: true);
        }
        else
        {
            tab.Dispose();
            TrimManagedMemory();
            RebuildTabStrip();
        }
    }

    private static void TrimManagedMemory()
    {
        GCSettings.LargeObjectHeapCompactionMode = GCLargeObjectHeapCompactionMode.CompactOnce;
        GC.Collect(2, GCCollectionMode.Aggressive, blocking: true, compacting: true);
    }

    private void CycleTab(int delta)
    {
        if (_tabs.Count == 0)
            return;

        if (_activeTab is null)
        {
            SwitchToTab(delta >= 0 ? _tabs[0] : _tabs[^1]);
            return;
        }

        int currentIdx = _tabs.IndexOf(_activeTab);
        int nextIdx = ((currentIdx + delta) % _tabs.Count + _tabs.Count) % _tabs.Count;
        SwitchToTab(_tabs[nextIdx]);
    }

    private void RebuildTabStrip()
    {
        Style normalStyle = (Style)FindResource("ToolbarButtonStyle");
        Style activeStyle = (Style)FindResource("ToolbarActiveButtonStyle");

        HomeTabButton.Style = _activeTab is null ? activeStyle : normalStyle;

        TabsContainer.Children.Clear();
        foreach (DocumentTabState tab in _tabs)
        {
            DocumentTabState captured = tab;
            bool isActive = ReferenceEquals(_activeTab, tab);

            var tabBorder = new Border
            {
                Background = (Brush)FindResource(isActive ? "SurfaceBgBrush" : "CardBgBrush"),
                BorderBrush = (Brush)FindResource(isActive ? "ButtonActiveBorderBrush" : "BorderLineBrush"),
                BorderThickness = isActive ? new Thickness(1, 1, 1, 0) : new Thickness(1),
                CornerRadius = new CornerRadius(5, 5, 0, 0),
                Margin = new Thickness(0, 0, 3, isActive ? 0 : 2),
                Padding = new Thickness(10, 4, 6, 4),
                MaxWidth = 220,
                Cursor = Cursors.Hand,
                ToolTip = captured.FilePath,
                Opacity = isActive ? 1.0 : 0.85
            };

            var contentPanel = new DockPanel { LastChildFill = true };

            var closeBtn = new Button
            {
                Style = normalStyle,
                MinHeight = 18,
                Padding = new Thickness(4, 0, 4, 0),
                Margin = new Thickness(6, 0, 0, 0),
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = "Cerrar pestaña (Ctrl+W)",
                Content = new TextBlock
                {
                    Text = "✕",
                    FontSize = 10,
                    Foreground = (Brush)FindResource("TextSecondaryBrush")
                }
            };
            closeBtn.Click += (_, ev) =>
            {
                ev.Handled = true;
                CloseTab(captured);
            };
            DockPanel.SetDock(closeBtn, Dock.Right);
            contentPanel.Children.Add(closeBtn);

            var titleBlock = new TextBlock
            {
                Text = captured.FileName,
                FontSize = 12,
                FontWeight = isActive ? FontWeights.SemiBold : FontWeights.Normal,
                Foreground = (Brush)FindResource("TextPrimaryBrush"),
                TextTrimming = TextTrimming.CharacterEllipsis,
                VerticalAlignment = VerticalAlignment.Center
            };
            contentPanel.Children.Add(titleBlock);

            tabBorder.Child = contentPanel;
            tabBorder.MouseLeftButtonUp += (_, _) => SwitchToTab(captured);
            tabBorder.MouseDown += (_, ev) =>
            {
                if (ev.ChangedButton == MouseButton.Middle)
                {
                    ev.Handled = true;
                    CloseTab(captured);
                }
            };

            TabsContainer.Children.Add(tabBorder);
        }
    }

    private void HomeTabButton_Click(object sender, RoutedEventArgs e) => SwitchToTab(null);

    private void ScheduleHistorySave()
    {
        if (_session is null)
            return;

        _saveHistoryTimer.Stop();
        _saveHistoryTimer.Start();
    }

    private void SaveCurrentReadingState()
    {
        if (_session is null)
            return;

        ReadingHistoryStore.Upsert(new ReadingHistoryEntry
        {
            FilePath = _session.FilePath,
            LastPageIndex = _currentPageIndex,
            PageCount = _session.PageCount,
            ZoomMode = _zoomMode,
            Zoom = _zoom,
            RotationSteps = _rotationSteps,
            LastOpenedUtc = DateTime.UtcNow
        });
    }

    private void RefreshRecentFiles()
    {
        List<ReadingHistoryEntry> recent = ReadingHistoryStore.LoadRecent();
        RecentFilesList.ItemsSource = recent;
        RecentFilesSection.Visibility = recent.Count > 0 ? Visibility.Visible : Visibility.Collapsed;

        if (recent.Count > 0)
        {
            _lastRecentFilePath = recent[0].FilePath;
            ContinueReadingButton.Visibility = Visibility.Visible;
            ContinueReadingButtonText.Text = $"Continuar: {recent[0].FileName}";
            ContinueReadingButton.ToolTip = $"Retomar {recent[0].FileName} ({recent[0].ProgressLabel})";
        }
        else
        {
            _lastRecentFilePath = null;
            ContinueReadingButton.Visibility = Visibility.Collapsed;
        }
    }

    // --- Sesiones de lectura programadas y cronómetro optimizado ---

    private void SyncSessionRuntimeStates()
    {
        foreach (ReadingSessionPlan plan in _readingSessions)
        {
            bool isActive = ReferenceEquals(plan, _activeReadingSession);
            plan.SetRuntimeState(isActive, isActive && _isSessionTimerRunning);
        }
    }

    private void RefreshSessionsUI()
    {
        SyncSessionRuntimeStates();
        SessionsList.ItemsSource = null;
        SessionsList.ItemsSource = _readingSessions;
        NoSessionsText.Visibility = _readingSessions.Count == 0 ? Visibility.Visible : Visibility.Collapsed;
        UpdateActiveSessionTimerUI();
    }

    private void UpdateActiveSessionTimerUI()
    {
        SyncSessionRuntimeStates();

        if (_activeReadingSession is null)
        {
            ActiveSessionTimerBox.Visibility = Visibility.Collapsed;
            StartQuickSessionButton.Visibility = Visibility.Visible;
            return;
        }

        StartQuickSessionButton.Visibility = Visibility.Collapsed;
        ActiveSessionTimerBox.Visibility = Visibility.Visible;

        string icon = _activeReadingSession.IsCompletedToday ? "✅" : (_isSessionTimerRunning ? "⏱" : "⏸");
        ActiveSessionTimerText.Text = $"{icon} {_activeReadingSession.Name}  {_activeReadingSession.TodayProgressText}";
        PauseResumeTimerIcon.Text = _isSessionTimerRunning ? "⏸" : "▶";
    }

    private void SessionTimer_Tick(object? sender, EventArgs e)
    {
        if (_activeReadingSession is null || !_isSessionTimerRunning)
        {
            _sessionTimer.Stop();
            return;
        }

        _activeReadingSession.AddSecond();
        _unsavedSessionSeconds++;

        if (_unsavedSessionSeconds >= 30)
        {
            _unsavedSessionSeconds = 0;
            ReadingSessionStore.Save(_readingSessions);
        }

        UpdateActiveSessionTimerUI();
    }

    private void ActivateReadingSession(ReadingSessionPlan plan, bool openLinkedFile)
    {
        if (openLinkedFile && !string.IsNullOrWhiteSpace(plan.FilePath))
        {
            if (File.Exists(plan.FilePath))
            {
                if (_session is null || !string.Equals(_session.FilePath, plan.FilePath, StringComparison.OrdinalIgnoreCase))
                {
                    OpenDocument(plan.FilePath);
                }
            }
            else
            {
                MessageBox.Show(
                    this,
                    $"No se encontró el archivo vinculado:\n{plan.FilePath}\n\nPuedes editar la sesión para elegir otro PDF.",
                    "Archivo no encontrado",
                    MessageBoxButton.OK,
                    MessageBoxImage.Warning);
                return;
            }
        }

        _activeReadingSession = plan;
        _isSessionTimerRunning = true;
        _unsavedSessionSeconds = 0;
        _sessionTimer.Start();
        UpdateActiveSessionTimerUI();
    }

    private void NewSessionButton_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new ReadingSessionDialog(suggestedFilePath: _session?.FilePath)
        {
            Owner = this
        };

        if (dialog.ShowDialog() == true)
        {
            var plan = new ReadingSessionPlan
            {
                Name = dialog.SessionName,
                FilePath = dialog.SelectedFilePath,
                TargetMinutes = dialog.TargetMinutes
            };

            _readingSessions.Add(plan);
            ReadingSessionStore.Save(_readingSessions);
            RefreshSessionsUI();
        }
    }

    private void StartSessionButton_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement el && el.Tag is string id)
        {
            ReadingSessionPlan? plan = _readingSessions.FirstOrDefault(s => s.Id == id);
            if (plan is null)
                return;

            // Si ya es la sesión activa, el mismo botón permite pausar o reanudar al instante
            if (ReferenceEquals(_activeReadingSession, plan))
            {
                PauseResumeTimerButton_Click(sender, e);
                return;
            }

            ActivateReadingSession(plan, openLinkedFile: true);
        }
    }

    private void EditSessionButton_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement el && el.Tag is string id)
        {
            ReadingSessionPlan? plan = _readingSessions.FirstOrDefault(s => s.Id == id);
            if (plan is null)
                return;

            var dialog = new ReadingSessionDialog(existing: plan)
            {
                Owner = this
            };

            if (dialog.ShowDialog() == true)
            {
                plan.Name = dialog.SessionName;
                plan.FilePath = dialog.SelectedFilePath;
                plan.TargetMinutes = dialog.TargetMinutes;

                ReadingSessionStore.Save(_readingSessions);
                RefreshSessionsUI();
            }
        }
    }

    private void DeleteSessionButton_Click(object sender, RoutedEventArgs e)
    {
        if (sender is FrameworkElement el && el.Tag is string id)
        {
            ReadingSessionPlan? plan = _readingSessions.FirstOrDefault(s => s.Id == id);
            if (plan is null)
                return;

            if (ReferenceEquals(_activeReadingSession, plan))
                StopActiveSessionTimer();

            _readingSessions.Remove(plan);
            ReadingSessionStore.Save(_readingSessions);
            RefreshSessionsUI();
        }
    }

    private void StartQuickSessionButton_Click(object sender, RoutedEventArgs e)
    {
        if (_readingSessions.Count == 0)
        {
            NewSessionButton_Click(sender, e);
            if (_readingSessions.Count > 0)
                ActivateReadingSession(_readingSessions[^1], openLinkedFile: _session is null);
            return;
        }

        var menu = new ContextMenu();
        foreach (ReadingSessionPlan plan in _readingSessions)
        {
            ReadingSessionPlan captured = plan;
            var item = new MenuItem
            {
                Header = $"▶ {captured.Name} ({captured.TodayProgressText})"
            };
            item.Click += (_, _) => ActivateReadingSession(captured, openLinkedFile: true);
            menu.Items.Add(item);
        }

        menu.Items.Add(new Separator());
        var createItem = new MenuItem { Header = "+ Nueva sesión..." };
        createItem.Click += (_, _) =>
        {
            NewSessionButton_Click(sender, e);
            if (_readingSessions.Count > 0 && _activeReadingSession is null)
                ActivateReadingSession(_readingSessions[^1], openLinkedFile: _session is null);
        };
        menu.Items.Add(createItem);

        menu.PlacementTarget = StartQuickSessionButton;
        menu.IsOpen = true;
    }

    private void PauseResumeTimerButton_Click(object sender, RoutedEventArgs e)
    {
        if (_activeReadingSession is null)
            return;

        _isSessionTimerRunning = !_isSessionTimerRunning;
        if (_isSessionTimerRunning)
        {
            _sessionTimer.Start();
        }
        else
        {
            _sessionTimer.Stop();
            _unsavedSessionSeconds = 0;
            ReadingSessionStore.Save(_readingSessions);
        }

        UpdateActiveSessionTimerUI();
    }

    private void StopTimerButton_Click(object sender, RoutedEventArgs e) => StopActiveSessionTimer();

    private void StopActiveSessionTimer()
    {
        _sessionTimer.Stop();
        _isSessionTimerRunning = false;
        _unsavedSessionSeconds = 0;
        _activeReadingSession = null;

        ReadingSessionStore.Save(_readingSessions);
        RefreshSessionsUI();
    }

    private void ContinueReadingButton_Click(object sender, RoutedEventArgs e)
    {
        if (!string.IsNullOrWhiteSpace(_lastRecentFilePath) && File.Exists(_lastRecentFilePath))
        {
            OpenDocument(_lastRecentFilePath);
        }
        else
        {
            RefreshRecentFiles();
        }
    }

    private async void CheckUpdatesButton_Click(object sender, RoutedEventArgs e)
    {
        CheckUpdatesButton.IsEnabled = false;
        CheckUpdatesButtonText.Text = "Comprobando...";

        try
        {
            UpdateCheckResult result = await UpdateChecker.CheckLatestAsync();

            if (result.IsUpdateAvailable)
            {
                MessageBoxResult answer = MessageBox.Show(
                    this,
                    $"¡Hay una nueva versión disponible de NiroPDF!\n\n" +
                    $"Versión instalada: v{result.CurrentVersion}\n" +
                    $"Última versión: v{result.LatestVersion}\n\n" +
                    $"¿Quieres abrir la página de descarga en GitHub?",
                    "Actualización disponible",
                    MessageBoxButton.YesNo,
                    MessageBoxImage.Information);

                if (answer == MessageBoxResult.Yes)
                {
                    string targetUrl = result.ReleaseUrl;
                    Process.Start(new ProcessStartInfo(targetUrl) { UseShellExecute = true });
                }
            }
            else
            {
                MessageBox.Show(
                    this,
                    $"Ya tienes la última versión de NiroPDF (v{result.CurrentVersion}).",
                    "Sin actualizaciones pendientes",
                    MessageBoxButton.OK,
                    MessageBoxImage.Information);
            }
        }
        catch (Exception ex)
        {
            MessageBox.Show(
                this,
                $"No se pudo comprobar si hay actualizaciones.\nVerifica tu conexión a Internet.\n\nDetalle: {ex.Message}",
                "Error al buscar actualizaciones",
                MessageBoxButton.OK,
                MessageBoxImage.Warning);
        }
        finally
        {
            CheckUpdatesButtonText.Text = "↻ Buscar actualizaciones";
            CheckUpdatesButton.IsEnabled = true;
        }
    }

    // --- Panel lateral: Índice y Miniaturas ---

    private void SetSidebarVisibility(bool visible)
    {
        if (_session is null)
            visible = false;

        if (_isSidebarVisible && !visible && SidebarColumn.Width.Value > 0)
        {
            _lastSidebarWidth = SidebarColumn.Width.Value;
        }

        _isSidebarVisible = visible;

        if (visible)
        {
            SidebarPanel.Visibility = Visibility.Visible;
            SidebarSplitter.Visibility = Visibility.Visible;
            SidebarColumn.MinWidth = 170;
            SidebarColumn.MaxWidth = 480;
            SidebarColumn.Width = new GridLength(_lastSidebarWidth, GridUnitType.Pixel);
            SplitterColumn.Width = new GridLength(4, GridUnitType.Pixel);

            if (_activeTab is not null && SidebarTabs.SelectedIndex == 1)
            {
                RequestThumbnailsAroundPage(_activeTab, _currentPageIndex);
            }
        }
        else
        {
            SidebarPanel.Visibility = Visibility.Collapsed;
            SidebarSplitter.Visibility = Visibility.Collapsed;
            SidebarColumn.MinWidth = 0;
            SidebarColumn.Width = new GridLength(0, GridUnitType.Pixel);
            SplitterColumn.Width = new GridLength(0, GridUnitType.Pixel);

            // Liberar miniaturas en caché cuando se oculta el panel lateral
            _activeTab?.ClearThumbnails();
        }

        UpdateControlsState();
    }

    private void RequestThumbnailsAroundPage(DocumentTabState tab, int centerPage)
    {
        RequestThumbnailsRange(tab, centerPage - 4, centerPage + 8);
    }

    /// <summary>
    /// Carga miniaturas bajo demanda solo para el rango visible (+ margen) y mantiene un caché acotado (LRU).
    /// </summary>
    private void RequestThumbnailsRange(DocumentTabState tab, int startPage, int endPage)
    {
        if (tab.Session is null || tab.ThumbnailItems.Count == 0)
            return;

        int maxPage = tab.ThumbnailItems.Count - 1;
        int clampedStart = Math.Clamp(startPage, 0, maxPage);
        int clampedEnd = Math.Clamp(endPage, clampedStart, maxPage);
        int center = (clampedStart + clampedEnd) / 2;

        // Liberar miniaturas lejanas si superamos el límite del caché acotado
        if (tab.LoadedThumbnailPages.Count > MaxCachedThumbnails)
        {
            List<int> toEvict = tab.LoadedThumbnailPages
                .Where(p => p < clampedStart - 4 || p > clampedEnd + 4)
                .OrderByDescending(p => Math.Abs(p - center))
                .Take(tab.LoadedThumbnailPages.Count - MaxCachedThumbnails)
                .ToList();

            foreach (int pageIdx in toEvict)
            {
                if (pageIdx >= 0 && pageIdx < tab.ThumbnailItems.Count)
                    tab.ThumbnailItems[pageIdx].Image = null;
                tab.LoadedThumbnailPages.Remove(pageIdx);
            }
        }

        // Recopilar solo las páginas faltantes ordenadas por cercanía al centro visible
        List<int> missingPages = [];
        for (int i = clampedStart; i <= clampedEnd; i++)
        {
            if (tab.ThumbnailItems[i].Image is null)
                missingPages.Add(i);
        }

        if (missingPages.Count == 0)
            return;

        missingPages.Sort((a, b) => Math.Abs(a - center).CompareTo(Math.Abs(b - center)));

        tab.CancelThumbnails();
        var cts = new CancellationTokenSource();
        tab.ThumbnailCts = cts;

        PdfDocumentSession sessionRef = tab.Session;
        List<ThumbnailItem> itemsRef = tab.ThumbnailItems;
        CancellationToken token = cts.Token;

        _ = Task.Run(() =>
        {
            foreach (int pageIdx in missingPages)
            {
                if (token.IsCancellationRequested)
                    return;

                try
                {
                    BitmapSource thumb = sessionRef.RenderThumbnail(pageIdx);
                    ThumbnailItem targetItem = itemsRef[pageIdx];

                    if (token.IsCancellationRequested)
                        return;

                    Dispatcher.InvokeAsync(() =>
                    {
                        if (!token.IsCancellationRequested && ReferenceEquals(_activeTab, tab))
                        {
                            targetItem.Image = thumb;
                            tab.LoadedThumbnailPages.Add(pageIdx);
                        }
                    }, DispatcherPriority.Background);
                }
                catch (ObjectDisposedException)
                {
                    return;
                }
                catch
                {
                    // Ignorar fallo puntual de miniatura
                }
            }
        }, token);
    }

    private void ThumbnailsList_ScrollChanged(object sender, ScrollChangedEventArgs e)
    {
        if (!_isSidebarVisible || _activeTab is null || SidebarTabs.SelectedIndex != 1)
            return;

        int firstVisible = Math.Max(0, (int)Math.Floor(e.VerticalOffset));
        int visibleCount = Math.Max(4, (int)Math.Ceiling(e.ViewportHeight));
        RequestThumbnailsRange(_activeTab, firstVisible - 3, firstVisible + visibleCount + 5);
    }

    private void SyncThumbnailSelection()
    {
        if (_thumbnailItems.Count == 0 || _currentPageIndex < 0 || _currentPageIndex >= _thumbnailItems.Count)
            return;

        _isSyncingThumbnailSelection = true;
        ThumbnailsList.SelectedIndex = _currentPageIndex;
        if (_isSidebarVisible && SidebarTabs.SelectedIndex == 1)
        {
            ThumbnailsList.ScrollIntoView(_thumbnailItems[_currentPageIndex]);
            if (_activeTab is not null)
                RequestThumbnailsAroundPage(_activeTab, _currentPageIndex);
        }
        _isSyncingThumbnailSelection = false;
    }

    // --- Navegación y renderizado ---

    private void GoToPage(int pageIndex, bool scrollToBottom = false, bool recordJump = false)
    {
        if (_session is null)
            return;

        int clamped = Math.Clamp(pageIndex, 0, _session.PageCount - 1);
        if (clamped == _currentPageIndex && PageImage.Source is not null)
        {
            PageNumberBox.Text = (_currentPageIndex + 1).ToString();
            return;
        }

        if (_activeTab is not null && (recordJump || Math.Abs(clamped - _currentPageIndex) > 1))
        {
            _activeTab.BackHistory.Push(_currentPageIndex);
            _activeTab.ForwardHistory.Clear();
        }

        _currentPageIndex = clamped;
        ClearTextSelection();
        RenderCurrentPage();
        SyncThumbnailSelection();
        ScheduleHistorySave();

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

    private void NavigateJumpHistory(bool back)
    {
        if (_session is null || _activeTab is null)
            return;

        Stack<int> source = back ? _activeTab.BackHistory : _activeTab.ForwardHistory;
        Stack<int> target = back ? _activeTab.ForwardHistory : _activeTab.BackHistory;

        if (source.Count == 0)
            return;

        int destPage = source.Pop();
        target.Push(_currentPageIndex);

        _currentPageIndex = Math.Clamp(destPage, 0, _session.PageCount - 1);
        ClearTextSelection();
        RenderCurrentPage();
        SyncThumbnailSelection();
        ScheduleHistorySave();
        PageScrollViewer.ScrollToTop();
    }

    private void RenderCurrentPage()
    {
        if (_session is null)
            return;

        double effectiveZoom = ComputeEffectiveZoom();
        _zoom = effectiveZoom;

        DpiScale dpi = VisualTreeHelper.GetDpi(this);
        PageImage.Source = _session.RenderPage(_currentPageIndex, effectiveZoom, dpi.DpiScaleX, _rotationSteps, ThemeManager.CurrentTheme);

        var (widthPts, heightPts) = _session.GetPageSize(_currentPageIndex);
        double widthMm = widthPts * 25.4 / 72.0;
        double heightMm = heightPts * 25.4 / 72.0;
        int rotationDeg = ((_rotationSteps % 4) + 4) % 4 * 90;
        string rotationLabel = rotationDeg == 0 ? "" : $"  |  {rotationDeg}°";

        PageNumberBox.Text = (_currentPageIndex + 1).ToString();
        ZoomPercentText.Text = $"{effectiveZoom * 100:0}%";
        PageInfoText.Text = $"{widthMm:0} × {heightMm:0} mm  |  {effectiveZoom * 100:0}%{rotationLabel}";
        StatusText.Text = _session.FilePath;

        RenderTextSelection(effectiveZoom, dpi.DpiScaleX);
        RenderSearchHighlights(effectiveZoom, dpi.DpiScaleX);
        UpdateControlsState();
    }

    private double ComputeEffectiveZoom()
    {
        if (_session is null || _zoomMode == ZoomMode.Manual)
            return Math.Clamp(_zoom, MinZoom, MaxZoom);

        double viewportW = PageScrollViewer.ViewportWidth > 0
            ? PageScrollViewer.ViewportWidth
            : PageScrollViewer.ActualWidth;
        double viewportH = PageScrollViewer.ViewportHeight > 0
            ? PageScrollViewer.ViewportHeight
            : PageScrollViewer.ActualHeight;

        if (viewportW <= PageMarginDip || viewportH <= PageMarginDip)
            return 1.0;

        var (widthPts, heightPts) = _session.GetPageSize(_currentPageIndex);
        int normalizedRot = ((_rotationSteps % 4) + 4) % 4;
        bool swapAxes = normalizedRot is 1 or 3;

        double pageWidthDip = (swapAxes ? heightPts : widthPts) * (96.0 / 72.0);
        double pageHeightDip = (swapAxes ? widthPts : heightPts) * (96.0 / 72.0);

        double availableW = Math.Max(100.0, viewportW - PageMarginDip);
        double availableH = Math.Max(100.0, viewportH - PageMarginDip);

        double fitWidthZoom = availableW / pageWidthDip;
        double fitPageZoom = Math.Min(fitWidthZoom, availableH / pageHeightDip);

        double target = _zoomMode == ZoomMode.FitPage ? fitPageZoom : fitWidthZoom;
        return Math.Clamp(target, MinZoom, MaxZoom);
    }

    private void UpdateControlsState()
    {
        bool hasDoc = _session is not null;

        SidebarToggleButton.IsEnabled = hasDoc;
        PageNumberBox.IsEnabled = hasDoc;
        PrevPageButton.IsEnabled = hasDoc && _currentPageIndex > 0;
        NextPageButton.IsEnabled = hasDoc && _session is not null && _currentPageIndex < _session.PageCount - 1;

        ZoomOutButton.IsEnabled = hasDoc;
        ZoomResetButton.IsEnabled = hasDoc;
        ZoomInButton.IsEnabled = hasDoc;
        FitWidthButton.IsEnabled = hasDoc;
        FitPageButton.IsEnabled = hasDoc;
        RotateLeftButton.IsEnabled = hasDoc;
        RotateRightButton.IsEnabled = hasDoc;
        SearchToggleButton.IsEnabled = hasDoc;

        Style normalStyle = (Style)FindResource("ToolbarButtonStyle");
        Style activeStyle = (Style)FindResource("ToolbarActiveButtonStyle");

        SidebarToggleButton.Style = hasDoc && _isSidebarVisible ? activeStyle : normalStyle;
        FitWidthButton.Style = hasDoc && _zoomMode == ZoomMode.FitWidth ? activeStyle : normalStyle;
        FitPageButton.Style = hasDoc && _zoomMode == ZoomMode.FitPage ? activeStyle : normalStyle;
        SearchToggleButton.Style = hasDoc && SearchBarBorder.Visibility == Visibility.Visible ? activeStyle : normalStyle;
        SearchMatchCaseButton.Style = _searchMatchCase ? activeStyle : normalStyle;
    }

    private void SetManualZoom(double newZoom)
    {
        if (_session is null)
            return;

        _zoomMode = ZoomMode.Manual;
        _zoom = Math.Clamp(newZoom, MinZoom, MaxZoom);
        RenderCurrentPage();
        ScheduleHistorySave();
    }

    private void SetZoomMode(ZoomMode mode)
    {
        if (_session is null)
            return;

        _zoomMode = mode;
        RenderCurrentPage();
        ScheduleHistorySave();
    }

    private void RotateBy(int deltaSteps)
    {
        if (_session is null)
            return;

        _rotationSteps = ((_rotationSteps + deltaSteps) % 4 + 4) % 4;
        RenderCurrentPage();
        ScheduleHistorySave();
    }

    // --- Eventos de barra de herramientas y panel lateral ---

    private void SidebarToggleButton_Click(object sender, RoutedEventArgs e) => SetSidebarVisibility(!_isSidebarVisible);
    private void PrevPageButton_Click(object sender, RoutedEventArgs e) => GoToPage(_currentPageIndex - 1);
    private void NextPageButton_Click(object sender, RoutedEventArgs e) => GoToPage(_currentPageIndex + 1);
    private void ZoomInButton_Click(object sender, RoutedEventArgs e) => SetManualZoom(_zoom * ZoomStepFactor);
    private void ZoomOutButton_Click(object sender, RoutedEventArgs e) => SetManualZoom(_zoom / ZoomStepFactor);
    private void ZoomResetButton_Click(object sender, RoutedEventArgs e) => SetManualZoom(1.0);
    private void FitWidthButton_Click(object sender, RoutedEventArgs e) => SetZoomMode(ZoomMode.FitWidth);
    private void FitPageButton_Click(object sender, RoutedEventArgs e) => SetZoomMode(ZoomMode.FitPage);
    private void RotateLeftButton_Click(object sender, RoutedEventArgs e) => RotateBy(-1);
    private void RotateRightButton_Click(object sender, RoutedEventArgs e) => RotateBy(1);
    private void SearchToggleButton_Click(object sender, RoutedEventArgs e)
    {
        if (SearchBarBorder.Visibility == Visibility.Visible)
            CloseSearchBar();
        else
            OpenSearchBar();
    }

    private void ThemeToggleButton_Click(object sender, RoutedEventArgs e) => CycleReadingTheme();
    private void FullscreenButton_Click(object sender, RoutedEventArgs e) => ToggleFullscreen();

    private void CycleReadingTheme()
    {
        ReadingTheme next = ThemeManager.GetNextTheme(ThemeManager.CurrentTheme);
        ThemeManager.ApplyTheme(next);
        ThemeButtonText.Text = ThemeManager.GetThemeButtonLabel(next);

        AppSettingsStore.Save(new AppSettings { Theme = next });

        if (_session is not null)
            RenderCurrentPage();

        RebuildTabStrip();
        _appendixWindow?.RefreshTheme();
    }

    private void ToggleFullscreen()
    {
        if (!_isFullscreen)
        {
            _preFullscreenState = WindowState;
            _preFullscreenStyle = WindowStyle;
            _preFullscreenResizeMode = ResizeMode;
            _preFullscreenSidebarVisible = _isSidebarVisible;

            _isFullscreen = true;
            TabStripBorder.Visibility = Visibility.Collapsed;
            TopToolbarBorder.Visibility = Visibility.Collapsed;
            BottomStatusBarBorder.Visibility = Visibility.Collapsed;
            if (_isSidebarVisible)
                SetSidebarVisibility(false);

            WindowStyle = WindowStyle.None;
            ResizeMode = ResizeMode.NoResize;
            WindowState = WindowState.Normal;
            WindowState = WindowState.Maximized;
        }
        else
        {
            _isFullscreen = false;
            WindowStyle = _preFullscreenStyle;
            ResizeMode = _preFullscreenResizeMode;
            WindowState = _preFullscreenState;

            TabStripBorder.Visibility = Visibility.Visible;
            TopToolbarBorder.Visibility = Visibility.Visible;
            BottomStatusBarBorder.Visibility = Visibility.Visible;
            if (_preFullscreenSidebarVisible && _session is not null)
                SetSidebarVisibility(true);
        }
    }

    private void SidebarTabs_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (!ReferenceEquals(e.Source, SidebarTabs))
            return;

        if (_isSidebarVisible && _activeTab is not null && SidebarTabs.SelectedIndex == 1)
        {
            RequestThumbnailsAroundPage(_activeTab, _currentPageIndex);
            SyncThumbnailSelection();
        }
        else if (_activeTab is not null && SidebarTabs.SelectedIndex == 0)
        {
            // Al cambiar a la pestaña de Índice, liberamos las miniaturas para mantener RAM mínima
            _activeTab.ClearThumbnails();
        }
    }

    private void BookmarksTree_SelectedItemChanged(object sender, RoutedPropertyChangedEventArgs<object> e)
    {
        if (e.NewValue is PdfBookmarkItem bookmark && bookmark.PageIndex.HasValue)
        {
            GoToPage(bookmark.PageIndex.Value, recordJump: true);
        }
    }

    private void ThumbnailsList_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_isSyncingThumbnailSelection)
            return;

        if (ThumbnailsList.SelectedItem is ThumbnailItem item)
        {
            GoToPage(item.PageIndex);
        }
    }

    // --- Caja de número de página ---

    private void PageNumberBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            CommitPageNumberInput();
            Keyboard.ClearFocus();
            e.Handled = true;
        }
        else if (e.Key == Key.Escape)
        {
            if (_session is not null)
                PageNumberBox.Text = (_currentPageIndex + 1).ToString();
            Keyboard.ClearFocus();
            e.Handled = true;
        }
    }

    private void PageNumberBox_LostFocus(object sender, RoutedEventArgs e)
    {
        if (_session is not null)
            PageNumberBox.Text = (_currentPageIndex + 1).ToString();
    }

    private void CommitPageNumberInput()
    {
        if (_session is null)
            return;

        if (int.TryParse(PageNumberBox.Text.Trim(), out int requestedPage))
        {
            GoToPage(requestedPage - 1);
        }
        else
        {
            PageNumberBox.Text = (_currentPageIndex + 1).ToString();
        }
    }

    // --- Atajos de teclado ---

    private void Window_PreviewKeyDown(object sender, KeyEventArgs e)
    {
        ModifierKeys mods = Keyboard.Modifiers;

        if (e.Key == Key.F11)
        {
            ToggleFullscreen();
            e.Handled = true;
            return;
        }

        if (e.Key == Key.F12 && _session is not null)
        {
            SetSidebarVisibility(!_isSidebarVisible);
            e.Handled = true;
            return;
        }

        if (e.Key == Key.F3 && _session is not null && _searchMatches.Count > 0)
        {
            NavigateMatch(mods == ModifierKeys.Shift ? -1 : 1);
            e.Handled = true;
            return;
        }

        if (e.Key == Key.Escape)
        {
            if (SearchBarBorder.Visibility == Visibility.Visible)
            {
                CloseSearchBar();
                e.Handled = true;
                return;
            }
            if (_selectionCharCount > 0)
            {
                ClearTextSelection();
                e.Handled = true;
                return;
            }
            if (_isFullscreen)
            {
                ToggleFullscreen();
                e.Handled = true;
                return;
            }
        }

        if (mods == ModifierKeys.Alt)
        {
            Key actualKey = e.Key == Key.System ? e.SystemKey : e.Key;
            if (actualKey == Key.Left && _session is not null)
            {
                NavigateJumpHistory(back: true);
                e.Handled = true;
                return;
            }
            if (actualKey == Key.Right && _session is not null)
            {
                NavigateJumpHistory(back: false);
                e.Handled = true;
                return;
            }
        }

        if (mods == (ModifierKeys.Control | ModifierKeys.Shift) && e.Key == Key.Tab)
        {
            CycleTab(-1);
            e.Handled = true;
            return;
        }

        if (mods == ModifierKeys.Control && e.Key == Key.Tab)
        {
            CycleTab(1);
            e.Handled = true;
            return;
        }

        if (mods == (ModifierKeys.Control | ModifierKeys.Shift) && e.Key == Key.A && _session is not null)
        {
            MarkCurrentPageAsAppendix();
            e.Handled = true;
            return;
        }

        if (mods == ModifierKeys.Control)
        {
            switch (e.Key)
            {
                case Key.O:
                    OpenButton_Click(sender, e);
                    e.Handled = true;
                    return;
                case Key.W:
                    if (_activeTab is not null)
                        CloseTab(_activeTab);
                    e.Handled = true;
                    return;
                case Key.B:
                    if (_session is not null)
                        SetSidebarVisibility(!_isSidebarVisible);
                    e.Handled = true;
                    return;
                case Key.C:
                    if (_session is not null && _selectionCharCount > 0 && !PageNumberBox.IsKeyboardFocused && !SearchBox.IsKeyboardFocused)
                    {
                        CopySelectedText();
                        e.Handled = true;
                    }
                    return;
                case Key.F:
                    if (_session is not null)
                        OpenSearchBar();
                    e.Handled = true;
                    return;
                case Key.Add:
                case Key.OemPlus:
                    SetManualZoom(_zoom * ZoomStepFactor);
                    e.Handled = true;
                    return;
                case Key.Subtract:
                case Key.OemMinus:
                    SetManualZoom(_zoom / ZoomStepFactor);
                    e.Handled = true;
                    return;
                case Key.D0:
                case Key.NumPad0:
                    SetZoomMode(ZoomMode.FitPage);
                    e.Handled = true;
                    return;
                case Key.D1:
                case Key.NumPad1:
                    SetManualZoom(1.0);
                    e.Handled = true;
                    return;
                case Key.D2:
                case Key.NumPad2:
                    SetZoomMode(ZoomMode.FitWidth);
                    e.Handled = true;
                    return;
                case Key.L:
                    RotateBy(-1);
                    e.Handled = true;
                    return;
                case Key.R:
                    RotateBy(1);
                    e.Handled = true;
                    return;
                case Key.T:
                    CycleReadingTheme();
                    e.Handled = true;
                    return;
            }
        }

        if (_session is null || PageNumberBox.IsKeyboardFocused || SearchBox.IsKeyboardFocused)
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
            case Key.Space:
                GoToPage(mods == ModifierKeys.Shift ? _currentPageIndex - 1 : _currentPageIndex + 1);
                e.Handled = true;
                break;
            case Key.Home:
                GoToPage(0);
                e.Handled = true;
                break;
            case Key.End:
                GoToPage(_session.PageCount - 1);
                e.Handled = true;
                break;
        }
    }

    // --- Rueda del ratón y redimensionado ---

    private void PageScrollViewer_PreviewMouseWheel(object sender, MouseWheelEventArgs e)
    {
        if (_session is null)
            return;

        if (Keyboard.Modifiers == ModifierKeys.Control)
        {
            double factor = e.Delta > 0 ? ZoomStepFactor : 1.0 / ZoomStepFactor;
            SetManualZoom(_zoom * factor);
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
        if (PageNumberBox.IsKeyboardFocused || SearchBox.IsKeyboardFocused)
            Keyboard.ClearFocus();

        if (e.ChangedButton == MouseButton.XButton1 && _session is not null)
        {
            NavigateJumpHistory(back: true);
            e.Handled = true;
        }
        else if (e.ChangedButton == MouseButton.XButton2 && _session is not null)
        {
            NavigateJumpHistory(back: false);
            e.Handled = true;
        }
    }

    private void PageScrollViewer_SizeChanged(object sender, SizeChangedEventArgs e)
    {
        if (_session is null || _zoomMode == ZoomMode.Manual)
            return;

        _resizeDebounceTimer.Stop();
        _resizeDebounceTimer.Start();
    }

    // --- Selección de texto (Ctrl+C) y enlaces clicables ---

    private void PageSurfaceGrid_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
    {
        if (_session is null)
            return;

        if (PageNumberBox.IsKeyboardFocused || SearchBox.IsKeyboardFocused)
            Keyboard.ClearFocus();

        Point pos = e.GetPosition(PageImage);
        _mouseDownPos = pos;

        DpiScale dpi = VisualTreeHelper.GetDpi(this);

        // Doble clic: seleccionar palabra completa
        if (e.ClickCount == 2)
        {
            int clickedChar = _session.HitTestCharIndex(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps, 10.0);
            if (clickedChar >= 0)
            {
                var (wordStart, wordCount) = _session.GetWordBoundsAt(_currentPageIndex, clickedChar);
                if (wordCount > 0)
                {
                    _selectionStartChar = wordStart;
                    _selectionCharCount = wordCount;
                    _isSelectingText = false;
                    _pendingLinkTarget = null;
                    RenderTextSelection(_zoom, dpi.DpiScaleX);
                    e.Handled = true;
                    return;
                }
            }
        }

        _pendingLinkTarget = _session.HitTestLink(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps);
        _selectionAnchorChar = _session.HitTestCharIndex(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps, 12.0);

        ClearTextSelection();

        if (_selectionAnchorChar >= 0)
        {
            _isSelectingText = true;
            PageSurfaceGrid.CaptureMouse();
        }
    }

    private void PageSurfaceGrid_MouseMove(object sender, MouseEventArgs e)
    {
        if (_session is null)
            return;

        Point pos = e.GetPosition(PageImage);
        DpiScale dpi = VisualTreeHelper.GetDpi(this);

        if (_isSelectingText && e.LeftButton == MouseButtonState.Pressed && _selectionAnchorChar >= 0)
        {
            double dist = (pos - _mouseDownPos).Length;
            if (dist < 3.0)
                return;

            _pendingLinkTarget = null;

            int currentChar = _session.HitTestCharIndex(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps, 20.0);
            if (currentChar >= 0)
            {
                int start = Math.Min(_selectionAnchorChar, currentChar);
                int end = Math.Max(_selectionAnchorChar, currentChar);
                int count = end - start + 1;

                if (start != _selectionStartChar || count != _selectionCharCount)
                {
                    _selectionStartChar = start;
                    _selectionCharCount = count;
                    RenderTextSelection(_zoom, dpi.DpiScaleX);
                }
            }
            return;
        }

        // Hover (con throttle ligero para mantener el cursor súper fluido)
        long now = Environment.TickCount64;
        if (now - _lastHoverCheckTick < 40)
            return;
        _lastHoverCheckTick = now;

        PdfLinkTarget? link = _session.HitTestLink(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps);
        if (link is not null)
        {
            PageSurfaceGrid.Cursor = Cursors.Hand;
            StatusText.Text = link.PageIndex.HasValue
                ? $"Enlace interno → Página {link.PageIndex.Value + 1}"
                : $"Enlace externo → {link.Uri}";
            return;
        }

        int charIdx = _session.HitTestCharIndex(_currentPageIndex, pos, _zoom, dpi.DpiScaleX, _rotationSteps, 6.0);
        PageSurfaceGrid.Cursor = charIdx >= 0 ? Cursors.IBeam : Cursors.Arrow;
        if (StatusText.Text != _session.FilePath)
            StatusText.Text = _session.FilePath;
    }

    private void PageSurfaceGrid_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
    {
        if (_isSelectingText)
        {
            _isSelectingText = false;
            if (PageSurfaceGrid.IsMouseCaptured)
                PageSurfaceGrid.ReleaseMouseCapture();
        }

        if (_pendingLinkTarget is not null && _session is not null)
        {
            Point pos = e.GetPosition(PageImage);
            PdfLinkTarget link = _pendingLinkTarget;
            _pendingLinkTarget = null;

            if ((pos - _mouseDownPos).Length <= 4.0)
            {
                OpenLinkTarget(link);
            }
        }
    }

    private void PageSurfaceGrid_MouseLeave(object sender, MouseEventArgs e)
    {
        if (!_isSelectingText)
        {
            PageSurfaceGrid.Cursor = Cursors.Arrow;
            if (_session is not null && StatusText.Text.StartsWith("Enlace", StringComparison.Ordinal))
                StatusText.Text = _session.FilePath;
        }
    }

    private void OpenLinkTarget(PdfLinkTarget link)
    {
        if (link.PageIndex.HasValue)
        {
            GoToPage(link.PageIndex.Value, recordJump: true);
            return;
        }

        if (!string.IsNullOrWhiteSpace(link.Uri) &&
            Uri.TryCreate(link.Uri, UriKind.Absolute, out Uri? parsed) &&
            (parsed.Scheme == Uri.UriSchemeHttp || parsed.Scheme == Uri.UriSchemeHttps || parsed.Scheme == Uri.UriSchemeMailto))
        {
            try
            {
                Process.Start(new ProcessStartInfo(parsed.AbsoluteUri) { UseShellExecute = true });
            }
            catch (Exception ex)
            {
                StatusText.Text = $"No se pudo abrir el enlace: {ex.Message}";
            }
        }
    }

    private void RenderTextSelection(double effectiveZoom, double dpiScale)
    {
        SelectionCanvas.Children.Clear();

        if (_session is null || _selectionStartChar < 0 || _selectionCharCount <= 0)
            return;

        List<Rect> rects = _session.GetTextRangeRects(
            _currentPageIndex,
            _selectionStartChar,
            _selectionCharCount,
            effectiveZoom,
            dpiScale,
            _rotationSteps);

        Brush selectionFill = new SolidColorBrush(Color.FromArgb(0x55, 0x2B, 0x7D, 0xE9));
        selectionFill.Freeze();

        foreach (Rect rect in rects)
        {
            var shape = new Rectangle
            {
                Width = rect.Width,
                Height = rect.Height,
                Fill = selectionFill,
                RadiusX = 1.5,
                RadiusY = 1.5
            };
            Canvas.SetLeft(shape, rect.X);
            Canvas.SetTop(shape, rect.Y);
            SelectionCanvas.Children.Add(shape);
        }
    }

    private void ClearTextSelection()
    {
        _selectionStartChar = -1;
        _selectionCharCount = 0;
        SelectionCanvas.Children.Clear();
    }

    private void CopySelectedText()
    {
        if (_session is null || _selectionStartChar < 0 || _selectionCharCount <= 0)
            return;

        string text = _session.GetTextRange(_currentPageIndex, _selectionStartChar, _selectionCharCount);
        if (string.IsNullOrEmpty(text))
            return;

        try
        {
            Clipboard.SetText(text);
            StatusText.Text = $"Texto copiado al portapapeles ({text.Length} caracteres)";
        }
        catch
        {
            StatusText.Text = "No se pudo copiar al portapapeles.";
        }
    }

    // --- Búsqueda de texto (Ctrl+F) ---

    private void OpenSearchBar()
    {
        if (_session is null)
            return;

        SearchBarBorder.Visibility = Visibility.Visible;
        UpdateControlsState();
        SearchBox.Focus();
        SearchBox.SelectAll();
    }

    private void CloseSearchBar()
    {
        _searchDebounceTimer.Stop();
        CancelActiveSearch();

        _searchMatches = [];
        _activeMatchIndex = -1;
        _lastExecutedQuery = string.Empty;

        SearchBarBorder.Visibility = Visibility.Collapsed;
        SearchCountText.Text = string.Empty;
        SearchPrevButton.IsEnabled = false;
        SearchNextButton.IsEnabled = false;
        HighlightCanvas.Children.Clear();

        if (SearchBox.IsKeyboardFocused)
            Keyboard.ClearFocus();

        UpdateControlsState();
    }

    private void CancelActiveSearch()
    {
        if (_searchCts is not null)
        {
            _searchCts.Cancel();
            _searchCts.Dispose();
            _searchCts = null;
        }
    }

    private void SearchBox_TextChanged(object sender, TextChangedEventArgs e)
    {
        if (_session is null)
            return;

        _searchDebounceTimer.Stop();
        if (string.IsNullOrWhiteSpace(SearchBox.Text))
        {
            CancelActiveSearch();
            _searchMatches = [];
            _activeMatchIndex = -1;
            _lastExecutedQuery = string.Empty;
            SearchCountText.Text = string.Empty;
            SearchPrevButton.IsEnabled = false;
            SearchNextButton.IsEnabled = false;
            HighlightCanvas.Children.Clear();
            return;
        }

        _searchDebounceTimer.Start();
    }

    private void SearchBox_PreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            _searchDebounceTimer.Stop();
            string currentQuery = SearchBox.Text;

            if (!string.Equals(currentQuery, _lastExecutedQuery, StringComparison.Ordinal))
            {
                ExecuteSearch();
            }
            else if (_searchMatches.Count > 0)
            {
                NavigateMatch(Keyboard.Modifiers == ModifierKeys.Shift ? -1 : 1);
            }

            e.Handled = true;
        }
        else if (e.Key == Key.Escape)
        {
            CloseSearchBar();
            e.Handled = true;
        }
    }

    private void SearchPrevButton_Click(object sender, RoutedEventArgs e) => NavigateMatch(-1);
    private void SearchNextButton_Click(object sender, RoutedEventArgs e) => NavigateMatch(1);
    private void SearchCloseButton_Click(object sender, RoutedEventArgs e) => CloseSearchBar();

    private void SearchMatchCaseButton_Click(object sender, RoutedEventArgs e)
    {
        _searchMatchCase = !_searchMatchCase;
        UpdateControlsState();
        if (!string.IsNullOrWhiteSpace(SearchBox.Text))
            ExecuteSearch();
    }

    private void ExecuteSearch()
    {
        if (_session is null)
            return;

        string query = SearchBox.Text;
        if (string.IsNullOrWhiteSpace(query))
            return;

        CancelActiveSearch();
        var cts = new CancellationTokenSource();
        _searchCts = cts;

        PdfDocumentSession sessionRef = _session;
        bool matchCase = _searchMatchCase;
        CancellationToken token = cts.Token;

        SearchCountText.Text = "Buscando...";
        SearchPrevButton.IsEnabled = false;
        SearchNextButton.IsEnabled = false;

        _ = Task.Run(() =>
        {
            try
            {
                List<PdfSearchMatch> matches = sessionRef.SearchText(query, matchCase, token);
                if (token.IsCancellationRequested)
                    return;

                Dispatcher.InvokeAsync(() =>
                {
                    if (token.IsCancellationRequested || !ReferenceEquals(_session, sessionRef))
                        return;

                    _lastExecutedQuery = query;
                    _searchMatches = matches;

                    if (_searchMatches.Count == 0)
                    {
                        _activeMatchIndex = -1;
                        SearchCountText.Text = "0 / 0";
                        SearchPrevButton.IsEnabled = false;
                        SearchNextButton.IsEnabled = false;
                        HighlightCanvas.Children.Clear();
                        return;
                    }

                    // Seleccionar la primera coincidencia en la página actual o posterior
                    int firstFromCurrent = _searchMatches.FindIndex(m => m.PageIndex >= _currentPageIndex);
                    _activeMatchIndex = firstFromCurrent >= 0 ? firstFromCurrent : 0;

                    SearchPrevButton.IsEnabled = true;
                    SearchNextButton.IsEnabled = true;
                    FocusActiveMatch();
                });
            }
            catch (ObjectDisposedException)
            {
                // Documento cerrado durante la búsqueda
            }
        }, token);
    }

    private void NavigateMatch(int delta)
    {
        if (_searchMatches.Count == 0)
            return;

        _activeMatchIndex = ((_activeMatchIndex + delta) % _searchMatches.Count + _searchMatches.Count) % _searchMatches.Count;
        FocusActiveMatch();
    }

    private void FocusActiveMatch()
    {
        if (_session is null || _activeMatchIndex < 0 || _activeMatchIndex >= _searchMatches.Count)
            return;

        PdfSearchMatch active = _searchMatches[_activeMatchIndex];
        SearchCountText.Text = $"{_activeMatchIndex + 1} / {_searchMatches.Count}";

        if (active.PageIndex != _currentPageIndex)
        {
            GoToPage(active.PageIndex);
        }
        else
        {
            DpiScale dpi = VisualTreeHelper.GetDpi(this);
            RenderSearchHighlights(_zoom, dpi.DpiScaleX);
        }

        ScrollActiveMatchIntoView();
    }

    private void RenderSearchHighlights(double effectiveZoom, double dpiScale)
    {
        HighlightCanvas.Children.Clear();

        if (_session is null || _searchMatches.Count == 0)
            return;

        List<PdfSearchMatch> pageMatches = _searchMatches
            .Where(m => m.PageIndex == _currentPageIndex)
            .ToList();

        if (pageMatches.Count == 0)
            return;

        PdfSearchMatch? activeMatch = _activeMatchIndex >= 0 && _activeMatchIndex < _searchMatches.Count
            ? _searchMatches[_activeMatchIndex]
            : null;

        List<(PdfSearchMatch Match, Rect DipRect)> rects = _session.GetHighlightRects(
            _currentPageIndex,
            pageMatches,
            effectiveZoom,
            dpiScale,
            _rotationSteps);

        Brush normalFill = new SolidColorBrush(Color.FromArgb(0x66, 0xFF, 0xD4, 0x00));
        Brush activeFill = new SolidColorBrush(Color.FromArgb(0x88, 0xFF, 0x7A, 0x00));
        Brush activeStroke = new SolidColorBrush(Color.FromRgb(0xD9, 0x62, 0x00));
        normalFill.Freeze();
        activeFill.Freeze();
        activeStroke.Freeze();

        foreach (var (match, rect) in rects)
        {
            bool isActive = activeMatch is not null && match == activeMatch;
            var shape = new Rectangle
            {
                Width = rect.Width,
                Height = rect.Height,
                Fill = isActive ? activeFill : normalFill,
                Stroke = isActive ? activeStroke : null,
                StrokeThickness = isActive ? 1.2 : 0,
                RadiusX = 2,
                RadiusY = 2,
                Tag = isActive ? "active" : null
            };

            Canvas.SetLeft(shape, rect.X);
            Canvas.SetTop(shape, rect.Y);
            HighlightCanvas.Children.Add(shape);
        }
    }

    private void ScrollActiveMatchIntoView()
    {
        Rectangle? activeShape = HighlightCanvas.Children
            .OfType<Rectangle>()
            .FirstOrDefault(r => Equals(r.Tag, "active"));

        if (activeShape is null)
            return;

        double targetY = Canvas.GetTop(activeShape) + 24.0;
        double viewportH = PageScrollViewer.ViewportHeight;
        if (viewportH <= 0)
            return;

        double currentTop = PageScrollViewer.VerticalOffset;
        double currentBottom = currentTop + viewportH;

        if (targetY < currentTop + 40 || targetY > currentBottom - 60)
        {
            double desiredOffset = Math.Max(0, targetY - viewportH * 0.35);
            PageScrollViewer.ScrollToVerticalOffset(desiredOffset);
        }
    }

    // --- Apéndices (menú contextual y ventana flotante) ---

    private void PageScrollViewer_ContextMenuOpening(object sender, ContextMenuEventArgs e)
    {
        if (_session is null)
        {
            e.Handled = true;
            return;
        }

        PageContextMenu.Items.Clear();

        if (_selectionCharCount > 0)
        {
            var copyItem = new MenuItem
            {
                Header = "Copiar texto seleccionado",
                InputGestureText = "Ctrl+C",
                FontWeight = FontWeights.SemiBold
            };
            copyItem.Click += (_, _) => CopySelectedText();
            PageContextMenu.Items.Add(copyItem);
            PageContextMenu.Items.Add(new Separator());
        }

        var markItem = new MenuItem
        {
            Header = $"Marcar página {_currentPageIndex + 1} como inicio de apéndice...",
            InputGestureText = "Ctrl+Shift+A"
        };
        markItem.Click += (_, _) => MarkCurrentPageAsAppendix();
        PageContextMenu.Items.Add(markItem);

        if (_appendices.Count > 0)
        {
            PageContextMenu.Items.Add(new Separator());

            if (_appendices.Count == 1)
            {
                AppendixEntry single = _appendices[0];
                var openSingle = new MenuItem
                {
                    Header = $"Abrir apéndice: {single.DisplayLabel}",
                    FontWeight = FontWeights.SemiBold
                };
                openSingle.Click += (_, _) => OpenAppendixWindow(single);
                PageContextMenu.Items.Add(openSingle);
            }
            else
            {
                var openMenu = new MenuItem
                {
                    Header = "Abrir apéndice",
                    FontWeight = FontWeights.SemiBold
                };

                foreach (AppendixEntry entry in _appendices)
                {
                    AppendixEntry captured = entry;
                    var subItem = new MenuItem { Header = captured.DisplayLabel };
                    subItem.Click += (_, _) => OpenAppendixWindow(captured);
                    openMenu.Items.Add(subItem);
                }

                PageContextMenu.Items.Add(openMenu);
            }

            PageContextMenu.Items.Add(new Separator());

            var removeMenu = new MenuItem { Header = "Eliminar apéndice" };
            foreach (AppendixEntry entry in _appendices)
            {
                AppendixEntry captured = entry;
                var subItem = new MenuItem { Header = captured.DisplayLabel };
                subItem.Click += (_, _) => RemoveAppendix(captured);
                removeMenu.Items.Add(subItem);
            }
            PageContextMenu.Items.Add(removeMenu);
        }
    }

    private void MarkCurrentPageAsAppendix()
    {
        if (_session is null)
            return;

        string defaultName = $"Apéndice {_appendices.Count + 1}";
        var dialog = new AppendixPromptDialog(_currentPageIndex + 1, defaultName)
        {
            Owner = this
        };

        if (dialog.ShowDialog() != true)
            return;

        var entry = new AppendixEntry
        {
            Name = dialog.AppendixName,
            StartPageIndex = _currentPageIndex
        };

        _appendices.Add(entry);
        _appendices = _appendices.OrderBy(a => a.StartPageIndex).ToList();
        AppendixStore.SaveForDocument(_session.FilePath, _appendices);

        if (_appendixWindow is not null)
            _appendixWindow.UpdateAppendices(_appendices);

        StatusText.Text = $"Apéndice guardado: {entry.DisplayLabel} (clic derecho para abrirlo en ventana separada)";
    }

    private void RemoveAppendix(AppendixEntry entry)
    {
        if (_session is null)
            return;

        _appendices.Remove(entry);
        AppendixStore.SaveForDocument(_session.FilePath, _appendices);

        if (_appendixWindow is not null)
        {
            if (_appendices.Count == 0)
                CloseAppendixWindow();
            else
                _appendixWindow.UpdateAppendices(_appendices);
        }

        StatusText.Text = $"Apéndice eliminado: {entry.Name}";
    }

    private void OpenAppendixWindow(AppendixEntry entry)
    {
        if (_session is null)
            return;

        if (_appendixWindow is null)
        {
            _appendixWindow = new AppendixWindow(_session, _appendices, entry)
            {
                Owner = this
            };
            _appendixWindow.Closed += (_, _) => _appendixWindow = null;
            _appendixWindow.Show();
        }
        else
        {
            _appendixWindow.UpdateAppendices(_appendices, entry);
            if (_appendixWindow.WindowState == WindowState.Minimized)
                _appendixWindow.WindowState = WindowState.Normal;
            _appendixWindow.Activate();
        }
    }

    private void CloseAppendixWindow()
    {
        if (_appendixWindow is not null)
        {
            AppendixWindow win = _appendixWindow;
            _appendixWindow = null;
            win.Close();
        }
    }

    // --- Historial de recientes en pantalla de inicio ---

    private void RecentFileCard_MouseLeftButtonUp(object sender, MouseButtonEventArgs e)
    {
        if (sender is FrameworkElement element && element.Tag is string filePath)
        {
            if (File.Exists(filePath))
            {
                OpenDocument(filePath);
            }
            else
            {
                ReadingHistoryStore.Remove(filePath);
                RefreshRecentFiles();
                MessageBox.Show(
                    this,
                    "El archivo ya no existe en su ubicación original y se quitó de recientes.",
                    "Archivo no encontrado",
                    MessageBoxButton.OK,
                    MessageBoxImage.Information);
            }
        }
    }

    private void RemoveRecentButton_Click(object sender, RoutedEventArgs e)
    {
        e.Handled = true;
        if (sender is FrameworkElement element && element.Tag is string filePath)
        {
            ReadingHistoryStore.Remove(filePath);
            RefreshRecentFiles();
        }
    }

    private void ClearHistoryButton_Click(object sender, RoutedEventArgs e)
    {
        ReadingHistoryStore.ClearAll();
        RefreshRecentFiles();
    }

    // --- Arrastrar y soltar ---

    private void Window_PreviewDragOver(object sender, DragEventArgs e)
    {
        if (TryGetDroppedPdfPath(e.Data, out _))
        {
            e.Effects = DragDropEffects.Copy;
            e.Handled = true;
        }
        else
        {
            e.Effects = DragDropEffects.None;
            e.Handled = true;
        }
    }

    private void Window_Drop(object sender, DragEventArgs e)
    {
        if (e.Data.GetDataPresent(DataFormats.FileDrop) &&
            e.Data.GetData(DataFormats.FileDrop) is string[] files)
        {
            foreach (string file in files)
            {
                if (File.Exists(file) && file.EndsWith(".pdf", StringComparison.OrdinalIgnoreCase))
                {
                    OpenDocument(file);
                }
            }
        }
    }

    private static bool TryGetDroppedPdfPath(IDataObject data, out string? pdfPath)
    {
        pdfPath = null;
        if (!data.GetDataPresent(DataFormats.FileDrop))
            return false;

        if (data.GetData(DataFormats.FileDrop) is string[] files && files.Length > 0)
        {
            string candidate = files[0];
            if (File.Exists(candidate) && candidate.EndsWith(".pdf", StringComparison.OrdinalIgnoreCase))
            {
                pdfPath = candidate;
                return true;
            }
        }

        return false;
    }

    protected override void OnClosed(EventArgs e)
    {
        _resizeDebounceTimer.Stop();
        _saveHistoryTimer.Stop();
        _searchDebounceTimer.Stop();
        _sessionTimer.Stop();
        ReadingSessionStore.Save(_readingSessions);
        CancelActiveSearch();
        SaveActiveTabRuntimeState();
        CloseAppendixWindow();

        foreach (DocumentTabState tab in _tabs)
            tab.Dispose();

        _tabs.Clear();
        _activeTab = null;
        _session = null;
        base.OnClosed(e);
    }
}
