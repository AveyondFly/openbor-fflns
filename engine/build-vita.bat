@rem
@rem OpenBOR - http://www.chronocrash.com
@rem -----------------------------------------------------------------------
@rem All rights reserved, see LICENSE in OpenBOR root for details.
@rem
@rem Copyright (c) 2004 - 2014 OpenBOR Team
@rem


@rem ----------------------- Bash NIX Shell Scripts ------------------------

@setlocal
@echo off
@rem set BUILDBATCH=1
set TOOLS=../tools/bin;../tools/7-Zip;../tools/svn/bin
set PATH=%TOOLS%
bash.exe build.sh 2
@endlocal

pause
