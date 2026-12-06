[CmdletBinding()]
param(
    [ValidateSet('x64')]
    [string] $Target = 'x64',
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release', 'MinSizeRel')]
    [string] $Configuration = 'RelWithDebInfo',
    [switch] $BuildInstaller,
    [switch] $SkipDeps
)

$ErrorActionPreference = 'Stop'

if ( $DebugPreference -eq 'Continue' ) {
    $VerbosePreference = 'Continue'
    $InformationPreference = 'Continue'
}

if ( ! ( [System.Environment]::Is64BitOperatingSystem ) ) {
    throw "Packaging script requires a 64-bit system to build and run."
}


if ( $PSVersionTable.PSVersion -lt '7.0.0' ) {
    Write-Warning 'The packaging script requires PowerShell Core 7. Install or upgrade your PowerShell version: https://aka.ms/pscore6'
    exit 2
}

function Package {
    trap {
        Pop-Location -Stack BuildTemp -ErrorAction 'SilentlyContinue'
        Write-Error $_
        Log-Group
        exit 2
    }

    $ScriptHome = $PSScriptRoot
    $ProjectRoot = Resolve-Path -Path "$PSScriptRoot/../.."
    $BuildSpecFile = "${ProjectRoot}/buildspec.json"

    $UtilityFunctions = Get-ChildItem -Path $PSScriptRoot/utils.pwsh/*.ps1 -Recurse

    foreach( $Utility in $UtilityFunctions ) {
        Write-Debug "Loading $($Utility.FullName)"
        . $Utility.FullName
    }

    $BuildSpec = Get-Content -Path ${BuildSpecFile} -Raw | ConvertFrom-Json
    $ProductName = $BuildSpec.name
    $ProductVersion = $BuildSpec.version

    $OutputName = "${ProductName}-${ProductVersion}-windows-${Target}"

    $Layouts = @(
        @{
            Tree = $Configuration
            Suffix = ''
            Staging = 'Package'
            IsccDefines = @()
        }
        @{
            Tree = "${Configuration}-obs30-32"
            Suffix = '-obs30-32'
            Staging = 'Package-obs30-32'
            IsccDefines = @('/DLegacy')
        }
    )

    if ( ! $SkipDeps ) {
        Install-BuildDependencies -WingetFile "${ScriptHome}/.Wingetfile"
    }

    foreach ( $Layout in $Layouts ) {
        if ( ! ( Test-Path -Path "${ProjectRoot}/release/$($Layout.Tree)" ) ) {
            throw "Install tree release/$($Layout.Tree) not found. Run the build script first."
        }
    }

    $RemoveArgs = @{
        ErrorAction = 'SilentlyContinue'
        Path = @(
            "${ProjectRoot}/release/${ProductName}-*-windows-*.zip"
            "${ProjectRoot}/release/${ProductName}-*-windows-*.exe"
        )
    }

    Remove-Item @RemoveArgs

    foreach ( $Layout in $Layouts ) {
        Log-Group "Archiving ${OutputName}$($Layout.Suffix)..."
        $CompressArgs = @{
            Path = (Get-ChildItem -Path "${ProjectRoot}/release/$($Layout.Tree)" -Exclude "${OutputName}*.*")
            CompressionLevel = 'Optimal'
            DestinationPath = "${ProjectRoot}/release/${OutputName}$($Layout.Suffix).zip"
            Verbose = ($Env:CI -ne $null)
        }
        Compress-Archive -Force @CompressArgs
        Log-Group
    }

    if ( ( $BuildInstaller ) ) {
        Log-Group "Packaging ${ProductName}..."

        $IsccFile = "${ProjectRoot}/build_${Target}/installer-Windows.generated.iss"
        if ( ! ( Test-Path -Path $IsccFile ) ) {
            throw 'InnoSetup install script not found. Run the build script or the CMake build and install procedures first.'
        }

        Push-Location -Stack BuildTemp
        Ensure-Location -Path "${ProjectRoot}/release"

        foreach ( $Layout in $Layouts ) {
            Log-Information "Creating InnoSetup installer ${OutputName}$($Layout.Suffix)-Installer..."

            if ( Test-Path -Path $Layout.Staging ) {
                Remove-Item -Path $Layout.Staging -Recurse -Force
            }
            Copy-Item -Path $Layout.Tree -Destination $Layout.Staging -Recurse

            $IsccArgs = @(
                $IsccFile
                $Layout.IsccDefines
                "/O${ProjectRoot}/release"
                "/F${OutputName}$($Layout.Suffix)-Installer"
            )
            Invoke-External iscc @IsccArgs
        }

        foreach ( $Layout in $Layouts ) {
            Remove-Item -Path $Layout.Staging -Recurse
        }

        Pop-Location -Stack BuildTemp

        Log-Group
    }
}

Package
