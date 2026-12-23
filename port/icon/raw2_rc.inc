// version information (what Explorer's Details page shows); the two .rc files set RAW2_WHAT and RAW2_FILE
1 ICON "raw2.ico"
1 VERSIONINFO
FILEVERSION RAW2_VERSION_NUMBERS
PRODUCTVERSION RAW2_VERSION_NUMBERS
FILEOS 0x40004L
FILETYPE 0x1L
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "FileDescription", RAW2_WHAT
      VALUE "ProductName", "WWE RAW 2 for Windows (unofficial port)"
      VALUE "FileVersion", RAW2_VERSION
      VALUE "ProductVersion", RAW2_VERSION
      VALUE "InternalName", RAW2_FILE
      VALUE "OriginalFilename", RAW2_FILE
      VALUE "Comments", "Needs the player's own disc. Not made or approved by the game's owners."
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
