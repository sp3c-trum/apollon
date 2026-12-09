# Krój Inter 4.1 (OFL), sumy kontrolne w README.
gui_font_files = files(
  'Inter-Bold.ttf',
  'Inter-Regular.ttf',
  'Inter-SemiBold.ttf',
  'OFL.txt',
)

fs = import('fs')
foreach f : gui_font_files
  fs.copyfile(f)
endforeach

install_data(gui_font_files, install_dir: get_option('datadir') / 'apollon' / 'fonts')
