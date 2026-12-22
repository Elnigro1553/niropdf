using System.Windows;

namespace LectorPdf.UI;

public partial class AppendixPromptDialog : Window
{
    public string AppendixName => NameTextBox.Text.Trim();

    public AppendixPromptDialog(int pageNumber, string defaultName)
    {
        InitializeComponent();
        PromptLabel.Text = $"Nombre para el apéndice que inicia en la página {pageNumber}:";
        NameTextBox.Text = defaultName;

        Loaded += (_, _) =>
        {
            NameTextBox.Focus();
            NameTextBox.SelectAll();
        };
    }

    private void SaveButton_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(NameTextBox.Text))
        {
            NameTextBox.Focus();
            return;
        }

        DialogResult = true;
    }
}
