# Fisk Media Widget

Widget nativo C++20 para Windows 10 e 11 x64. O aplicativo usa Win32, GDI+, WinHTTP e geração local de QR Code.

## Compilação

Instale Visual Studio 2022 Build Tools com o desenvolvimento para desktop em C++, Windows SDK, CMake 3.24 ou superior e Git. Na primeira execução, o CMake baixa nlohmann/json e QR-Code-generator. Execute:

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

O script compila em Release x64, executa os testes e copia o executável para `dist\FiskMediaWidget.exe`. O runtime do MSVC é vinculado estaticamente; não é necessário instalar o Visual C++ Redistributable.

## Instalador

Instale o Inno Setup 6.4.3 e execute, após o build:

```powershell
& 'C:\Program Files (x86)\Inno Setup 6\ISCC.exe' /DAppVersion=1.0.0 installer\FiskMediaWidget.iss
$hash = (Get-FileHash dist\FiskMediaWidget-Setup.exe -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  FiskMediaWidget-Setup.exe" | Out-File -Encoding ascii dist\FiskMediaWidget-Setup.exe.sha256
```

O resultado é `dist\FiskMediaWidget-Setup.exe`. O instalador é por usuário, não solicita administrador e instala em `%LOCALAPPDATA%\Programs\FiskMediaWidget`. Cria um atalho no menu Iniciar, habilita a inicialização automática no registro do usuário por padrão e inicia o widget ao terminar. A opção de inicialização automática pode ser desmarcada durante a instalação. Atualizações substituem os arquivos do programa e preservam `%LOCALAPPDATA%\FiskMediaWidget\config.json`; o desinstalador também preserva essa configuração e remove a entrada de inicialização automática.

Para instalação silenciosa, com inicialização automática habilitada:

```powershell
.\FiskMediaWidget-Setup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
```

Para desativar a inicialização automática durante uma instalação silenciosa, acrescente `/MERGETASKS="!autostart"`. A instalação silenciosa também inicia o widget. O desinstalador instalado aceita `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART`. Não há assinatura digital configurada para o executável ou instalador.

## Publicação no GitHub

O workflow `.github/workflows/release.yml` compila e testa no Windows, gera o instalador e o checksum SHA-256 e disponibiliza ambos como artefatos. A execução manual pelo GitHub Actions cria apenas os artefatos. Um push de tag no formato `vMAJOR.MINOR.PATCH`, por exemplo `v1.0.0`, também publica uma GitHub Release com `FiskMediaWidget-Setup.exe` e `FiskMediaWidget-Setup.exe.sha256`. Não crie nem envie a tag até aprovar a publicação.

```powershell
git tag v1.0.0
git push origin v1.0.0
```

O workflow usa o Inno Setup 6.4.3, validando o SHA-256 e a assinatura do download. O repositório precisa permitir que GitHub Actions escreva em `contents` para criar a release. Confira o checksum após baixar:

```powershell
Get-FileHash .\FiskMediaWidget-Setup.exe -Algorithm SHA256
```

## Configuração e dependências

O aplicativo mantém sua configuração em `%LOCALAPPDATA%\FiskMediaWidget\config.json`; não inclua configurações privadas ou arquivos `.env` em distribuições. A chave de cliente Firebase padrão faz parte do código e não substitui regras de acesso adequadas no Firebase. As bibliotecas nlohmann/json e QR-Code-generator têm licença MIT; mantenha os respectivos avisos de licença ao redistribuir.
