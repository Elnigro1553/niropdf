using System.IO;
using System.Windows;
using System.Windows.Controls;
using LectorPdf.Core.Viewer;
using Microsoft.Win32;

namespace LectorPdf.UI;

public partial class ReadingSessionDialog : Window
{
    public string SessionName => NameTextBox.Text.Trim();
    public string? SelectedFilePath { get; private set; }
    public int TargetMinutes { get; private set; } = 30;

    public ReadingSessionDialog(ReadingSessionPlan? existing = null, string? suggestedFilePath = null)
    {
        InitializeComponent();

        if (existing is not null)
        {
            Title = "Editar sesión de lectura";
            NameTextBox.Text = existing.Name;
            SelectedFilePath = existing.FilePath;
            TargetMinutes = existing.TargetMinutes;
        }
        else
        {
            SelectedFilePath = suggestedFilePath;
            TargetMinutes = 30;
        }

        UpdateFileDisplay();
        MinutesTextBox.Text = TargetMinutes.ToString();

        Loaded += (_, _) =>
        {
            NameTextBox.Focus();
            NameTextBox.SelectAll();
        };
    }

    private void UpdateFileDisplay()
    {
        FilePathTextBox.Text = string.IsNullOrWhiteSpace(SelectedFilePath)
            ? "(Ninguno — sirve para cualquier PDF)"
            : Path.GetFileName(SelectedFilePath);
        FilePathTextBox.ToolTip = SelectedFilePath;
    }

    private void BrowseFileButton_Click(object sender, RoutedEventArgs e)
    {
        OpenFileDialog dialog = new()
        {
            Title = "Seleccionar PDF para la sesión",
            Filter = "Documentos PDF (*.pdf)|*.pdf|Todos los archivos (*.*)|*.*",
            CheckFileExists = true
        };

        if (dialog.ShowDialog(this) == true)
        {
            SelectedFilePath = dialog.FileName;
            UpdateFileDisplay();

            if (string.IsNullOrWhiteSpace(NameTextBox.Text))
            {
                NameTextBox.Text = Path.GetFileNameWithoutExtension(dialog.FileName);
            }
        }
    }

    private void ClearFileButton_Click(object sender, RoutedEventArgs e)
    {
        SelectedFilePath = null;
        UpdateFileDisplay();
    }

    private void PresetButton_Click(object sender, RoutedEventArgs e)
    {
        if (sender is Button btn && btn.Tag is string s && int.TryParse(s, out int mins))
        {
            MinutesTextBox.Text = mins.ToString();
        }
    }

    private void SaveButton_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(NameTextBox.Text))
        {
            MessageBox.Show(this, "Escribe un nombre para la sesión.", "Nombre requerido", MessageBoxButton.OK, MessageBoxImage.Information);
            NameTextBox.Focus();
            return;
        }

        if (!int.TryParse(MinutesTextBox.Text.Trim(), out int minutes) || minutes <= 0 || minutes > 1440)
        {
            MessageBox.Show(this, "Ingresa un tiempo válido entre 1 y 1440 minutos.", "Tiempo inválido", MessageBoxButton.OK, MessageBoxImage.Information);
            MinutesTextBox.Focus();
            MinutesTextBox.SelectAll();
            return;
        }

        TargetMinutes = minutes;
        DialogResult = true;
    }
}
