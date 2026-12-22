using System.ComponentModel;
using System.Runtime.CompilerServices;
using System.Windows.Media.Imaging;

namespace LectorPdf.Core.Viewer;

/// <summary>
/// Elemento enlazable para la lista virtualizada de miniaturas de páginas.
/// </summary>
public sealed class ThumbnailItem : INotifyPropertyChanged
{
    private BitmapSource? _image;

    public int PageIndex { get; }
    public int PageNumber => PageIndex + 1;

    public BitmapSource? Image
    {
        get => _image;
        set
        {
            if (!ReferenceEquals(_image, value))
            {
                _image = value;
                OnPropertyChanged();
            }
        }
    }

    public ThumbnailItem(int pageIndex)
    {
        PageIndex = pageIndex;
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    private void OnPropertyChanged([CallerMemberName] string? propertyName = null)
        => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(propertyName));
}
