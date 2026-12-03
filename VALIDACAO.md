# Checklist antes de produção
- [ ] Compilar Release x64 no MSVC e executar CTest.
- [ ] Confirmar contrato Firebase, regras de acesso e URL real do QR.
- [ ] Testar Windows 10 22H2 e Windows 11; registrar builds.
- [ ] Testar tema claro/escuro, alto contraste, 100/125/150/200% DPI, múltiplos monitores.
- [ ] Validar overlay sem colisões, ocultação automática, tela cheia, reinício do Explorer, barra vertical e movimento de ícones; manter fallback se não seguro.
- [ ] Testar QR em dois celulares, PIN inválido, offline, 403, 429 e expiração.
- [ ] Testar teclado, foco, desligamento e suspensão.
- [ ] Medir 8h de idle (CPU, working set, private bytes, handles). Metas não medidas: CPU média <0,1%, working set <15 MB.
- [ ] Implementar e testar auto-start opcional e acessibilidade completa antes de declarar todos os requisitos da task atendidos.
