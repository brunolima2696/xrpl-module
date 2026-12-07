# Pistis — extensões do XRP Ledger

Fork do `rippled` que implementa o suporte do protocolo ao framework Pistis,
com políticas independentes para Depositantes e Tomadores.

## Amendment local

As extensões são controladas pelo amendment `PistisLending`, suportado pelo
fork com voto favorável por padrão (`DefaultYes`). Na PoC, a seção `[features]`
do `docker/xrpld.cfg` controla a habilitação local forçada. Alterar essa seção
não desativa amendments já ativados no ledger.

## Extensões do protocolo

| Transação ou objeto | Alteração |
| --- | --- |
| `VaultCreate`, `VaultSet` e `Vault` | Campo opcional `BorrowerDomainID` para a política do Tomador. |
| `LoanSet` | Sem campo novo: a política vem do Vault do Loan Broker, cujo `VaultID` é imutável. |
| `Loan` | Registro imutável de `CredentialIssuer` e `CredentialType` utilizados na autorização. |

A política do Depositante mantém o `DomainID` nativo, armazenado na emissão
de cotas do Vault. O comportamento de `VaultDeposit` permanece inalterado.

### Regras de autorização

- `VaultCreate` exige que o domínio do Tomador informado exista e seja não nulo.
- `VaultSet` permite incluir ou substituir `BorrowerDomainID` somente sem cotas
  em circulação e sem objetos `Loan` nos Loan Brokers vinculados
  (`tecHAS_OBLIGATIONS`). Empréstimos quitados ainda contam até a exclusão do
  objeto. Remover o campo (valor zero) é rejeitado com `tecNO_PERMISSION` em
  qualquer situação: um Vault que passou a ter política do Tomador não volta a
  ficar aberto. O conteúdo dos domínios continua administrável por seus
  proprietários.
- `LoanSet` lê a política do Vault do Loan Broker; assinar o `LoanBrokerID` já
  fixa o Vault. O Tomador é a contraparte da conta proprietária do Loan Broker.
- A autorização ocorre no ledger: basta uma Credential aceita e não expirada
  cujo par emissor/tipo pertença ao Permissioned Domain do Tomador. O primeiro
  par válido na ordem armazenada é registrado no Loan. Como no XLS-70, as
  Credentials expiradas do Tomador cujo par pertença ao domínio são apagadas;
  se não restar nenhuma válida, a transação termina em `tecEXPIRED`, sem criar
  o Loan nem mover fundos, mas a exclusão permanece.
- Sem `BorrowerDomainID`, a originação preserva o comportamento nativo.
  `LoanPay` e `LoanDelete` não revalidam credenciais; a revogação não extingue
  empréstimos existentes. Não há consulta a VCs, VPs, DIDs ou serviços externos.

## Adaptações do projeto

- Formatos de transações e objetos, campos serializados, modelos C++ gerados
  e invariantes atualizados para as extensões.
- Testes adicionados para autorização, rejeição, compatibilidade, revogação,
  registro da credencial e restrições de alteração da política.
- Docker independente do repositório do TCC e workflow manual de build/testes,
  com cache e publicação da imagem no GHCR quando habilitada. A imagem gerada
  pelo GitHub Actions fica disponível para download; o Compose em `docker/`
  aponta para a versão validada, fixada por digest, sem exigir compilação local.
  Os Dockerfiles permanecem disponíveis para gerar novas imagens.
- Contas, seeds e estado local excluídos do contexto Docker e ignorados pelo Git.
